#pragma once
#include "bundlelib.h"

// Shared by Core's staged analysis and both backends.
namespace vulbundle {
vector<string> genStaticBundle(const VulStaticBundle &bundle);
namespace detail {
inline const string CodeTab = "    ";
string _genStaticMemberTypeStr(const VulStaticBundleMember &member);
vector<string> _genStaticBundle(const VulStaticBundle &bundle);
}
}
