// Copyright (c) 2026 Meng Chengzhen, in Shandong University
// SPDX-License-Identifier: Apache-2.0

#include "scheduling_signals.hpp"
#include "apiinline/utils.hpp"
#include "call_analysis.hpp"
#include "instance.hpp"
#include "elaboration/definition.hpp"
#include "port_shape.h"
#include <algorithm>

namespace vulmodule::scheduling {
bool overlappingFields(const string &a, const string &b) {
    return a == b || a.starts_with(b + ".") || b.starts_with(a + ".");
}

namespace {
void merge(Signals &dest, const Signals &src) {
    dest.insert(src.begin(),src.end());
}

// Summarize each combinational body independently. Local values carry sets of
// signal origins. A request's valid depends on the reaching predicate alone,
// its arguments additionally on their expressions. Register Q cuts the path.
// The scheduling pass connects WIRE reads to preceding writers afterwards.
class Flow {
    const Domain &domain;
    ActionBody &body;
    Dependencies &signals;
    InvocationOrder *order;
    std::map<string, Signals> locals;
    std::set<string> wires, responses, activeLambdas;
    std::map<size_t, const CallRoute *> calls;
    const CallRoute *previous = nullptr;
    vector<apiinline::TokenInfo> tokens;
    vector<size_t> end;
    std::map<string, std::pair<size_t,size_t>> lambdas;

    string token(size_t i) const { return i < tokens.size() ? tokens[i].spelling : ""; }
    string field(size_t i, size_t limit) const {
        string name = token(i);
        while (i + 2 < limit && token(i+1) == "." && token(i+3) != "(") {
            name += "." + token(i+2);
            i += 2;
        }
        return name;
    }
    void assign(const string &name, Signals value, const Signals &gate, bool partial = false) {
        merge(value,gate);
        const string base = name.substr(0, name.find('.'));
        if (wires.contains(base)) {
            body.writes.insert(name);
            merge(signals[body.label + "/write/" + name],value);
        } else if (responses.contains(base)) {
            merge(signals[body.label + "/resp/" + base],value);
        }
        // A complete assignment replaces the reaching definition on this
        // path. Indexed stores and rejected handshakes can retain old data.
        if (partial) merge(locals[name],value);
        else {
            const string prefix = name + ".";
            for (auto it = locals.lower_bound(prefix); it != locals.end() && it->first.starts_with(prefix); )
                it = locals.erase(it);
            locals[name] = std::move(value);
        }
    }

    void invoke(const CallRoute &route) {
        if (order) order->emplace(route.offset, order->size());
        // Each alternative contributes data and predicate dependencies, but
        // consecutive attempts on the same CFG-checked port need only one
        // static callback slot. Never coalesce distinct aliases or move a
        // callback across another call whose relative order might change.
        if (previous && !route.ports.empty() && previous->ports == route.ports &&
            previous->targets == route.targets) return;
        previous = &route;
        body.calls.insert(body.calls.end(),route.targets.begin(),route.targets.end());
    }

    Signals request(const CallRoute &route, size_t open, size_t close, const Signals &gate) {
        if (route.targets.empty()) {
            invoke(route);
            return {};
        }
        auto portFor = [&](BlockId target) -> const VulStaticReqServ & {
            const auto &node = domain.services.at(target);
            return domain.instances.at(ownerId(target))->services.at(node.port);
        };
        const auto &signature = portFor(route.targets.front());
        const auto args = apiinline::splitTopLevelArgRanges(tokens, int(open + 1), int(close - 1));
        Signals result;
        for (auto target : route.targets) {
            const auto &name = domain.names.at(target);
            merge(signals[name + "/valid"],gate);
            if (signature.has_handshake) result.insert(name + "/ready");
        }
        for (size_t i = 0; i < std::min(args.size(), signature.param_order.size()); ++i) {
            size_t begin = args[i].data() - tokens.data();
            size_t last = begin + args[i].size();
            const auto &param = signature.param_order[i];
            Signals value;
            const bool input = param.kind == VulReqServParamKind::Arg;
            if (input) value = expression(begin,last,gate);
            else expression(begin+1,last,gate); // Evaluate any RESP destination indices.
            for (auto target : route.targets) {
                const auto &name = domain.names.at(target);
                const auto &port = portFor(target);
                if (input) {
                    auto &arg = signals[name + "/arg/" + port.args.at(param.index).name];
                    merge(arg,gate);
                    merge(arg,value);
                } else {
                    value.insert(name + "/resp/" + port.rets.at(param.index).name);
                }
            }
            if (!input) assign(field(begin,last), std::move(value), gate,
                               signature.has_handshake || token(last-1) == "]");
        }
        // Record the invocation, not the source position of the call. Nested
        // arguments execute first and lambdas run at their invocation site.
        invoke(route);
        return result;
    }

    Signals expression(size_t first, size_t last, Signals gate) {
        Signals result;
        for (size_t i = first; i < last; ++i) {
            const auto name = token(i);
            if (name == "&&" || name == "||" || name == "?") merge(gate,result);
            if (name == "(") {
                merge(result, expression(i+1,end[i],gate));
                i = end[i];
                continue;
            }
            if (tokens[i].kind != CXToken_Identifier || (i && token(i-1) == ".")) continue;
            if (auto route = calls.find(tokens[i].start); route != calls.end()) {
                size_t open = i + 1;
                while (open < last && token(open) != "(") ++open;
                if (open < last) {
                    merge(result,request(*route->second,open,end[open],gate));
                    calls.erase(route);
                    i = end[open];
                    continue;
                }
            }
            if (auto lambda = lambdas.find(name); lambda != lambdas.end() && token(i+1) == "(") {
                merge(result,expression(i+2,end[i+1],gate));
                if (!activeLambdas.insert(name).second)
                    throw VulException("E_SP_CYCLE: recursive function " + name + " in " + body.label);
                auto [a,b] = lambda->second;
                statements(a,b,gate);
                activeLambdas.erase(name);
                i = end[i+1];
                continue;
            }
            const auto path = field(i,last);
            if (wires.contains(name)) {
                body.reads.insert(path);
                result.insert(body.label + "/read/" + path);
            }
            for (const auto &[key,sources] : locals)
                if (overlappingFields(path,key)) merge(result,sources);
        }
        return result;
    }

    // Evaluate both conditional paths. Return the predicates which can
    // prevent execution of later statements (notably early stall/return).
    Signals statement(size_t &i, size_t last, const Signals &gate) {
        if (token(i) == "{") {
            size_t first = i + 1;
            i = end[i] + 1;
            return statements(first,i-1,gate);
        }
        if ((token(i) == "if" || token(i) == "for" || token(i) == "while" ||
             token(i) == "switch") && token(i+1) == "(") {
            const bool branch = token(i) == "if";
            auto controlled = expression(i+2,end[i+1],gate);
            merge(controlled,gate);
            i = end[i+1]+1;
            auto alternative = locals;
            auto exits = statement(i,last,controlled);
            if (branch && token(i) == "else") {
                ++i;
                locals.swap(alternative);
                merge(exits,statement(i,last,controlled));
            }
            // Join reaching definitions, including the fallthrough path
            // when a branch or loop body may not run.
            for (const auto &[name, sources] : alternative) merge(locals[name],sources);
            return exits;
        }
        const auto first = i;
        static const std::set<string> assignments{
            "=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=", "++", "--"};
        size_t equal = last, initializer = last;
        for (; i < last && token(i) != ";"; i = end[i] + 1) {
            // Each declarator is initialized before the next. Ignore commas
            // in template argument lists (e.g. an indexed REQUEST).
            if (token(i) == "," && equal < last &&
                apiinline::splitTopLevelArgRanges(tokens, int(first), int(i)).size() > 1) break;
            if (equal == last && assignments.contains(token(i))) equal = i;
            if ((token(i) == "{" || token(i) == "(") && i >= first+2 &&
                tokens[i-1].kind == CXToken_Identifier && token(first) != "return" &&
                (tokens[i-2].kind == CXToken_Identifier || tokens[i-2].kind == CXToken_Keyword) &&
                token(end[i]+1) == ";") initializer = i;
            if (token(i) == "{" && i > first &&
                (token(i-1) == ")" || token(i-1) == "]" || (equal < i && token(equal+1) == "["))) {
                if (equal < i && equal > first && token(equal+1) == "[" && token(end[i]+1) == ";")
                    lambdas[token(equal-1)] = {i+1,end[i]};
                else statements(i+1,end[i],gate);
                i = end[i] + 1;
                while (i < last && token(i) != ";") i = end[i]+1;
                if (i < last) ++i;
                return {};
            }
        }
        if (equal < i && equal > first) {
            // C++17 and later sequence the RHS before the LHS, including
            // subscript expressions on a plain '=' store.
            auto value = expression(equal+1,i,gate);
            auto index = first;
            while (index < equal && token(index) != "[") index = end[index]+1;
            auto lhs = index > first ? index-1 : first;
            while (lhs >= first+2 && token(lhs-1) == ".") lhs -= 2;
            if (token(equal) != "=") merge(value,expression(lhs,equal,gate));
            else if (index < equal) merge(value,expression(index,equal,gate));
            assign(field(lhs,equal),std::move(value),gate,index < equal);
        } else if (equal == first && equal + 1 < i) {
            assign(field(equal+1,i),expression(equal+1,i,gate),gate);
        } else if (initializer < i) {
            assign(token(initializer-1),expression(initializer+1,end[initializer],gate),gate);
        } else {
            expression(first,i,gate);
        }
        if (i < last && token(i++) == ",") return statement(i,last,gate);
        return token(first) == "return" ? gate : Signals{};
    }

    Signals statements(size_t i, size_t last, Signals gate) {
        Signals exits;
        while (i < last) {
            const auto previous = i;
            merge(exits,statement(i,last,gate));
            merge(gate,exits);
            if (i <= previous) ++i;
        }
        return exits;
    }

    void parse(const vector<string> &lines, const vector<ConfigRealValue> &shape) {
        using namespace vulmodule::detail;
        auto config = body.instance->connection_config;
        config["IDX"] = body.key.first.empty() ? 0 : body.key.second;
        auto code = activeConstexprCode(lowerPortIndexDims(joinCode(lines), shape, config), config);
        tokens = apiinline::tokenizeWithLibclang(code);
        end.resize(tokens.size());
        vector<size_t> stack;
        for (size_t i = 0; i < tokens.size(); ++i) {
            const auto &s = tokens[i].spelling;
            end[i] = i;
            if (s == "(" || s == "{" || s == "[") stack.push_back(i);
            if (s == ")" || s == "}" || s == "]") {
                if (stack.empty()) throw VulException("E_SP_ORDER: unbalanced expression in " + body.label);
                end[stack.back()] = i;
                stack.pop_back();
            }
        }
        if (!stack.empty()) throw VulException("E_SP_ORDER: unbalanced expression in " + body.label);
    }

public:
    Flow(const Domain &d, ActionBody &b, Dependencies &s, InvocationOrder *o)
        : domain(d),body(b),signals(s),order(o) {}

    void run(const CallRoutes &routes) {
        const auto &m = *body.instance;
        if (!m.definition || m.definition->body != vulcomponent::BodyKind::NativeVul) {
            for (const auto &r : routes) invoke(r);
            return;
        }
        for (const auto &wire : m.wires) wires.insert(wire.name);
        const auto &[name,index] = body.key;
        Signals gate;
        if (!name.empty()) {
            const auto &port = m.services.at(name);
            const auto &logic = m.serv_logic_blocks.at(name);
            for (const auto &arg : port.args) {
                wires.erase(arg.name);
                locals[arg.name] = {body.label + "/arg/" + arg.name};
            }
            for (const auto &ret : port.rets) {
                wires.erase(ret.name);
                responses.insert(ret.name);
            }
            if (port.has_handshake) {
                parse(logic.cond_codelines,port.port_dims);
                signals[body.label + "/ready"] = expression(0,tokens.size(),{});
                gate.insert(body.label + "/ready");
            }
            gate.insert(body.label + "/valid");
            parse(logic.codelines,port.port_dims);
        } else parse(m.tick_blocks.at(index).codelines,{});
        for (const auto &route : routes) calls[route.offset] = &route;
        statements(0,tokens.size(),gate);
        // Preserve calls even for syntactic constructs without local wire
        // effects. The physical port must still have a unique driver.
        for (const auto &[offset,route] : calls) invoke(*route);
    }
};
} // namespace

void analyzeSignals(const Domain &domain, ActionBody &body, const CallRoutes &routes, Dependencies &signals,
                    InvocationOrder *order) {
    Flow(domain,body,signals,order).run(routes);
}
} // namespace vulmodule::scheduling
