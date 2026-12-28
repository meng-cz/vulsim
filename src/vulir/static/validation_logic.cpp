#include "validation.hpp"
#include "markers.hpp"

namespace vulir::statics {
vector<string> assembleBlock(const Json &block) {
    const auto &text = defs::str(block.at("code").at("text"));
    vector<string> lines;
    size_t start = 0;
    for (auto end : block.at("ends").get<vector<size_t>>()) {
        lines.emplace_back(text,start,end-start);
        start = end;
    }
    return lines;
}

namespace defs {
vector<size_t> stopSites(const vector<string> &lines) {
    vector<size_t> sites;
    size_t offset = 0;
    for (const auto &line : lines) {
        constexpr auto marker = stageStop;
        for (size_t i = line.find(marker); i != string::npos; i = line.find(marker,i + marker.size()))
            sites.push_back(offset + i);
        offset += line.size();
    }
    return sites;
}

namespace {
void pipeCheck(bool ok, const string &path, const string &message) {
    require(ok,path,message,ErrorCode::IR_PIPE);
}

void validateOffsets(const Json &p, const Fields &ports, const string &path) {
    const auto &code = str(p.at("body").at("code").at("text"));
    std::set<std::pair<string,uint32_t>> used;
    vector<std::pair<size_t,size_t>> intervals;
    for (auto &[i,c] : p.at("calls").items()) {
        const string cp = path + "/calls/" + i, name = c.at("port");
        pipeCheck(p.at("requestStages").contains(name), cp + "/port", "Undeclared pipeline request");
        size_t begin = c.at("begin"), args = c.at("argsBegin"), end = c.at("end");
        pipeCheck(begin < code.size() && code.compare(begin,name.size(),name) == 0,
                  cp + "/begin", "Expected request name at call offset");
        pipeCheck(args > begin + name.size() && args <= code.size() && code[args-1] == '(',
                  cp + "/argsBegin", "Expected opening parenthesis before argument offset");
        pipeCheck(args < end && end <= code.size() && code[end-1] == ')' &&
                  (intervals.empty() || end > intervals.back().second), cp + "/end", "Bad call end or order");
        // A completed call may contain consecutive preceding calls. Crossing
        // intervals would cause argument replacement to consume another call.
        while (!intervals.empty() && intervals.back().second > begin) {
            pipeCheck(intervals.back().first >= args, cp + "/begin", "Crossed pipeline calls");
            intervals.pop_back();
        }
        intervals.emplace_back(begin,end);
        if (c.contains("coordinates")) {
            const auto &coord = str(c.at("coordinates").at("text"));
            auto prefix = std::string_view(code).substr(begin + name.size(),args - 1 - begin - name.size());
            pipeCheck(!coord.empty() && prefix.find('<') != string::npos && prefix.find('>') != string::npos &&
                      (coord == " " || prefix.find(coord) != string::npos), cp + "/coordinates", "Invalid coordinates");
        }
        auto n = count(ports.at(name)->at("dims"),cp);
        for (auto &[j,slot] : c.at("slots").items()) {
            uint32_t index = slot;
            pipeCheck(index < n && used.emplace(name,index).second, cp + "/slots/" + j,
                      "Unknown or repeated request slot");
        }
    }
    size_t next = 0;
    for (auto &[i,r] : p.at("returns").items()) {
        size_t pos = r;
        pipeCheck(pos >= next && pos < code.size() && code.compare(pos,6,"return") == 0,
                  path + "/returns/" + i, "Expected a return keyword in source order");
        next = pos + 6;
    }
}
} // namespace

void validateLogic(const Scope &scope, const Json &logic, const Fields &ports, const string &path) {
    auto objects = validateObjects(scope,logic.at("objects"),path + "/objects");
    std::set<string> implemented;
    auto behaviors = [&](const string &key, const string &kind) {
        for (auto &[i,b] : logic.at(key).items()) {
            string name = b.at("port"), where = path + "/" + key + "/" + i;
            require(ports.contains(name) && str(ports.at(name)->at("kind")) == kind &&
                    implemented.insert(name).second, where + "/port", "Invalid or repeated behavior");
            if (kind == "service")
                require(ports.at(name)->at("handshake") == b.contains("ready"), where + "/ready",
                        "Service readiness disagrees with handshake",ErrorCode::IR_HANDSHAKE);
        }
    };
    behaviors("services","service");
    behaviors("queries","query");
    for (const auto &[name,p] : ports)
        if (p->at("kind") == "query") require(implemented.contains(name),path + "/queries","Missing query " + name);

    std::set<string> pipelines, requests, endpoints;
    std::set<std::pair<string,string>> stages;
    for (auto &[i,t] : logic.at("ticks").items()) {
        if (!t.contains("stage")) continue;
        const auto &s = t.at("stage");
        const string pipeline = s.at("pipeline"), name = s.at("name"), where = path + "/ticks/" + i + "/stage";
        pipelines.insert(pipeline);
        require(stages.emplace(pipeline,name).second,where,"Duplicate lowered stage",ErrorCode::IR_STAGE);
        require(s.at("stopSites") == Json(stopSites(assembleBlock(t.at("body")))),
                where + "/stopSites","Incorrect stage stop offsets",ErrorCode::IR_STAGE);
    }
    for (auto &[i,p] : logic.at("pipelines").items()) {
        const string where = path + "/pipelines/" + i;
        pipeCheck(pipelines.insert(str(p.at("name"))).second,where + "/name","Duplicate pipeline");
        pipeCheck(p.at("latency") <= INT32_MAX,where + "/latency","Pipeline latency overflow");
        for (auto &[name,stage] : p.at("requestStages").items())
            pipeCheck(ports.contains(name) && ports.at(name)->at("kind") == "request" &&
                      requests.insert(name).second && stage <= p.at("latency"),
                      where + "/requestStages/" + name,"Invalid request or stage");
        std::map<string,size_t> roles;
        for (auto &[j,ep] : p.at("endpoints").items()) {
            const auto &name = str(ep);
            pipeCheck(objects.contains(name) && objects.at(name)->at("kind") == "register" &&
                      objects.at(name)->at("role") != "ordinary" && endpoints.insert(name).second,
                      where + "/endpoints/" + j, "Invalid or repeated pipeline endpoint");
            ++roles[str(objects.at(name)->at("role"))];
        }
        bool fixed = p.at("requestStages").empty();
        auto iv = roles["inputValid"], ov = roles["outputValid"];
        pipeCheck((!fixed || (roles["input"] && roles["output"])) && iv <= 1 && ov <= 1 &&
                  (iv == ov || (!fixed && !ov)),where + "/endpoints","Invalid pipeline endpoint pairing");
        validateOffsets(p,ports,where);
    }
    for (const auto &[name,o] : objects)
        if (o->contains("role") && o->at("role") != "ordinary")
            pipeCheck(endpoints.contains(name),path + "/objects","Missing pipeline endpoint " + name);
}
} // namespace defs
} // namespace vulir::statics
