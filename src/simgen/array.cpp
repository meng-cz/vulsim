#include "emission/names.hpp"
#include "detail.hpp"

namespace simgen::detail {

ChildLayout::ChildLayout(const VulStaticModuleInstance &mod) {
    std::map<string, size_t> by_type;
    for (const auto &child : mod.children) {
        const string &name = child->instance_path.back();
        const string type = emission::concreteClassName(*child);
        auto [entry, inserted] = by_type.emplace(type, groups.size());
        if (inserted) {
            const string field = child->inArray() ? "__vul_cells_" + type : "__instptr_" + name;
            groups.push_back({field, {}});
        }
        auto &nodes = groups[entry->second].nodes;
        slots.emplace(name, ChildSlot{entry->second, nodes.size()});
        nodes.push_back(child.get());
    }
}

const VulStaticModuleInstance &ChildLayout::node(const string &name) const {
    const auto slot = slots.at(name);
    return *groups[slot.group].nodes[slot.index];
}

// Use a constant or stride when possible. Arbitrary permutations (e.g. wraparound)
// are immutable tables, never a linear search through coordinates.
string indexExpression(vector<string> &out, const vector<size_t> &values,
                       const string &index, const string &table) {
    const size_t base = values.at(0);
    const size_t stride = values.size() > 1 && values[1] > base ? values[1] - base : 0;
    bool linear = true;
    for (size_t i = 1; i < values.size() && linear; ++i)
        linear = values[i] == base + stride * i;
    if (linear) {
        if (!stride) return std::to_string(base);
        string expr = stride == 1 ? index : "(" + index + ") * " + std::to_string(stride);
        if (base) expr += " + " + std::to_string(base);
        return expr;
    }
    string data;
    for (auto value : values) {
        if (!data.empty()) data += ", ";
        data += std::to_string(value);
    }
    out.push_back("static constexpr size_t " + table + "[] = {" + data + "};\n");
    return table + "[" + index + "]";
}

void emitChildStorage(ModuleGenContext &ctx) {
    std::set<string> includes;
    for (const auto &group : ctx.children.groups) {
        const auto &first = *group.nodes.front();
        const string type = emission::concreteClassName(first);
        const string &field = group.field;
        if (includes.insert(emission::simDeclPath(first)).second)
            ctx.decl_include_field.push_back("#include \"" + emission::simDeclPath(first) + "\"\n");
        if (!group.indexed()) {
            ctx.decl_private_field.push_back("std::unique_ptr<" + type + "> " + field + ";\n");
            ctx.impl_init_field.push_back(field + " = std::make_unique<" + type + ">(this);\n");
            if (!first.clockBoundary())
                ctx.impl_commit_field.push_back(field + "->" + ApplyTickFunctionName + "();\n");
            ctx.impl_sys_reset_field.push_back(field + "->reset();\n");
            continue;
        }

        ctx.decl_private_field.push_back("std::array<" + type + ", " + std::to_string(group.nodes.size()) +
            "> " + field + ";\n");
        vector<size_t> offsets;
        for (const auto *node : group.nodes)
            offsets.push_back(node->preorder_index - ctx.mod.preorder_index);
        auto &init = ctx.impl_init_field;
        init.push_back("for (size_t i = 0; i < " + field + ".size(); ++i) {\n");
        string id = indexExpression(init, offsets, "i", "__vul_offsets");
        if (ctx.mod.inArray()) id = "__vul_instance + " + id;
        init.push_back(CodeTab + field + "[i].__vul_bind(this, i, " + id + ");\n}\n");
        const string loop = "for (auto &cell : " + field + ") cell.";
        if (!first.clockBoundary())
            ctx.impl_commit_field.push_back(loop + ApplyTickFunctionName + "();\n");
        ctx.impl_sys_reset_field.push_back(loop + "reset();\n");
    }
}

void emitSchedule(ModuleGenContext &ctx, vector<string> &out) {
    // External priorities can interleave array elements and other services.
    // Only coalesce consecutive runs in the already validated schedule.
    std::map<vector<string>, vector<size_t>> schedules;
    for (const auto &node : ctx.definition.instances) {
        std::unordered_map<VulInstanceID, string> names;
        for (const auto &child : node->children)
            if (!child->clockBoundary()) names.emplace(child->instance_id, child->instance_path.back());
        vector<string> order;
        for (auto id : node->update_seq)
            order.push_back(id == node->instance_id ? "" : names.at(id));
        schedules[order].push_back(node->preorder_index);
    }
    if (schedules.size() > 1) out.push_back("switch (__vul_instance) {\n");
    for (const auto &[order, indices] : schedules) {
        if (schedules.size() > 1)
            for (auto id : indices) out.push_back("case " + std::to_string(id) + ":\n");
        for (size_t i = 0; i < order.size();) {
            const auto &name = order[i++];
            if (name.empty()) {
                for (const auto &pipe : ctx.mod.pipelines)
                    out.push_back(CodeTab + "__vul_pipeline_" + pipe.name + "_execute();\n");
                for (size_t j = 0; j < ctx.mod.tick_blocks.size(); ++j)
                    out.push_back(CodeTab + "__tick" + std::to_string(j) + "();\n");
                continue;
            }
            const auto first = ctx.children.slots.at(name);
            const auto &group = ctx.children.groups[first.group];
            if (!group.indexed()) {
                out.push_back(CodeTab + group.field + "->" + TickFunctionName + "();\n");
                continue;
            }
            vector<size_t> slots{first.index};
            while (i < order.size() && !order[i].empty()) {
                const auto next = ctx.children.slots.at(order[i]);
                if (next.group != first.group) break;
                slots.push_back(next.index);
                ++i;
            }
            out.push_back("for (size_t i = 0; i < " + std::to_string(slots.size()) + "; ++i) {\n");
            const string slot = indexExpression(out, slots, "i", "__vul_order");
            out.push_back(CodeTab + group.field + "[" + slot + "]." + TickFunctionName + "();\n}\n");
        }
        if (schedules.size() > 1) out.push_back("break;\n");
    }
    if (schedules.size() > 1) out.push_back("}\n");
}

} // namespace simgen::detail
