#pragma once

#include "port_shape.h"

string portBulkBody(const VulStaticReqServ &port, const string &callee, bool lambda = false,
                    const string &first_argument = {});
string portRuntimeSubscript(const string &index, const vector<ConfigRealValue> &dims);
string portRequestFacade(const VulStaticReqServ &port, bool runtime_index = false);
