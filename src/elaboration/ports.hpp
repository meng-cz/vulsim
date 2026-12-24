#pragma once

#include "module/transactions.hpp"
#include "vulir/declaration.hpp"

struct ReqServParseOptions {
    bool allow_handshake = false;
    bool allow_ready = false;
    bool allow_priority = false;
    bool allow_dims = true;
    std::optional<bool> handshake;
    std::optional<string> ready;
    std::optional<string> priority;
};

void bindSignature(const vulir::Declaration &, VulBoundPort &, ReqServParseOptions &);
