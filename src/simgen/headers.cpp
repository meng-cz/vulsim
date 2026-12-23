// Copyright (c) 2025 Meng Chengzhen, in Shandong University
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "headers.hpp"
#include "module/harness.hpp"
#include "toposort.hpp"

namespace simgen {
using namespace detail;

bool usesTestApi(const VulStaticTestHarnessModule &test) {
    auto uses = [](const vector<string> &lines) {
        for (const auto &line : lines)
            if (line.find("vul_test::") != string::npos || line.find("VUL_EVENT") != string::npos ||
                line.find("VUL_EXPECT_") != string::npos || line.find("VUL_TRANSFER") != string::npos)
                return true;
        return false;
    };
    if (uses(test.test_codelines) || uses(test.globalCodes)) return true;
    for (const auto &[_,service] : test.services)
        if (uses(service.codelines)) return true;
    return false;
}

void appendTestApi(vector<string> &out, const VulStaticBundleLib &bundles) {
    out.push_back("#include \"vul_test.hpp\"\n");
    for (const auto &bundle : bundles) {
        if (bundle.is_alias) continue;
        const auto &type = bundle.name;
        if (!bundle.enum_members.empty()) {
            string line = "inline auto vul_test_values(" + type + ") { return std::array{";
            for (const auto &item : bundle.enum_members)
                line += type + "::" + item.name + ",";
            out.push_back(line + "}; }\n");
        } else {
            string fields;
            for (const auto &item : bundle.members) {
                if (!fields.empty()) fields += ",";
                fields += "obj." + item.name;
            }
            for (string cv : {"", "const "})
                out.push_back("inline auto vul_test_fields(" + cv + type +
                              "& obj) { return std::tie(" + fields + "); }\n");
        }
    }
}

vector<string> genStaticConfigHeaderCode(const VulStaticConfigLib &configlib) {
    vector<string> out_lines = genHeaderPrelude();

    out_lines.push_back("#include \"common.h\"\n");
    out_lines.push_back("#include \"fixint.hpp\"\n");
    out_lines.push_back("\n");
    out_lines.push_back("// Configuration Items\n");
    out_lines.push_back("\n");

    for (const auto &cfg : configlib) {
        out_lines.push_back("constexpr int64_t " + cfg.first + " = " + std::to_string(cfg.second) + ";\n");
    }

    return out_lines;
}

vector<string> genStaticGlobalHelperHeaderCode(const vector<string> &helper_codes) {
    vector<string> out_lines = genHeaderPrelude();
    out_lines.push_back("#include \"common.h\"\n");
    out_lines.push_back("#include \"fixint.hpp\"\n");
    out_lines.push_back("\n");
    out_lines.push_back("// Global Helper Definitions\n");
    out_lines.push_back("\n");
    for (const auto &line : helper_codes) {
        if (line.ends_with("\n")) {
            out_lines.push_back(line);
        } else {
            out_lines.push_back(line + "\n");
        }
    }
    return out_lines;
}

vector<string> genStaticBundleHeaderCode(const VulStaticBundleLib &bundlelib) {
    vector<string> out_lines = genHeaderPrelude();

    out_lines.push_back("#include \"common.h\"\n");
    out_lines.push_back("#include \"config.h\"\n");
    out_lines.push_back("#include \"fixint.hpp\"\n");
    out_lines.push_back("\n");
    out_lines.push_back("// Bundle Definitions\n");
    out_lines.push_back("\n");


    for (const auto &bundle : bundlelib) {
        auto bundle_lines = _genStaticBundle(bundle);
        out_lines.insert(out_lines.end(), bundle_lines.begin(), bundle_lines.end());
        out_lines.push_back("\n");
    }

    return out_lines;
}

vector<string> genStaticProjectHeaderCode(
    const VulStaticConfigLib &configlib,
    const VulStaticBundleLib &bundlelib,
    const vector<string> &helper_codes
) {
    vector<string> out_lines = genHeaderPrelude();

    out_lines.push_back("#include \"common.h\"\n");
    out_lines.push_back("#include \"fixint.hpp\"\n");
    out_lines.push_back("\n");

    out_lines.push_back("// Configuration Items\n");
    out_lines.push_back("\n");
    for (const auto &cfg : configlib) {
        out_lines.push_back("constexpr int64_t " + cfg.first + " = " + std::to_string(cfg.second) + ";\n");
    }
    out_lines.push_back("\n");

    out_lines.push_back("// Bundle Definitions\n");
    out_lines.push_back("\n");
    for (const auto &bundle : bundlelib) {
        auto bundle_lines = _genStaticBundle(bundle);
        out_lines.insert(out_lines.end(), bundle_lines.begin(), bundle_lines.end());
        out_lines.push_back("\n");
    }

    out_lines.push_back("// Global Helper Definitions\n");
    out_lines.push_back("\n");
    for (const auto &line : helper_codes) {
        if (line.ends_with("\n")) {
            out_lines.push_back(line);
        } else {
            out_lines.push_back(line + "\n");
        }
    }

    return out_lines;
}


} // namespace simgen
