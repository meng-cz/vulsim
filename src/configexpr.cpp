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

#include "configexpr.hpp"

#include <algorithm>
#include <functional>
#include <queue>

using std::unique_ptr;
using std::make_unique;

namespace config_parser {

unique_ptr<vector<Token>> tokenizeConfigValueExpression(const string &expr, uint32_t &errpos, string &err) {
    err.clear(); errpos = 0;
    auto out = make_unique<vector<Token>>();
    size_t i = 0;
    const size_t n = expr.size();

    auto skipSpaces = [&]() {
        while (i < n && std::isspace(static_cast<unsigned char>(expr[i]))) ++i;
    };

    skipSpaces();
    while (i < n) {
        char c = expr[i];
        // number
        if (std::isdigit(static_cast<unsigned char>(c))) {
            size_t start = i;
            uint64_t val = 0;
            constexpr uint64_t max_magnitude = uint64_t{1} << 63;
            auto append = [&](uint64_t digit, uint64_t radix) {
                if (val > (max_magnitude - digit) / radix) {
                    err = "E_CONSTRAINT: integer literal exceeds signed 64-bit range";
                    errpos = start;
                    return false;
                }
                val = val * radix + digit;
                return true;
            };
            Token t;
            t.pos = start;
            if (c == '0' && i + 1 < n && (expr[i+1] == 'x' || expr[i+1] == 'X')) {
                // hex
                i += 2; // skip 0x
                if (i >= n || !std::isxdigit(static_cast<unsigned char>(expr[i]))) {
                    err = string("Invalid hex literal"); errpos = i; return nullptr;
                }
                while (i < n && std::isxdigit(static_cast<unsigned char>(expr[i]))) {
                    char ch = expr[i++];
                    int d = 0;
                    if (ch >= '0' && ch <= '9') d = ch - '0';
                    else if (ch >= 'a' && ch <= 'f') d = 10 + (ch - 'a');
                    else if (ch >= 'A' && ch <= 'F') d = 10 + (ch - 'A');
                    if (!append(d, 16)) return nullptr;
                }
            } else {
                // decimal
                while (i < n && std::isdigit(static_cast<unsigned char>(expr[i]))) {
                    if (!append(expr[i++] - '0', 10)) return nullptr;
                }
            }
            if (val == max_magnitude) {
                if (out->empty() || out->back().type != TokenType::UMinus) {
                    err = "E_CONSTRAINT: integer literal exceeds signed 64-bit range";
                    errpos = start;
                    return nullptr;
                }
                start = out->back().pos;
                out->pop_back();
                t.value = INT64_MIN;
            } else t.value = static_cast<ConfigRealValue>(val);
            t.type = TokenType::Number;
            t.text = expr.substr(start, i - start);
            // skip U or L suffix if any (e.g. 123U, 0x1AL)
            while (i < n && (expr[i] == 'U' || expr[i] == 'L')) ++i;
            out->push_back(std::move(t));
            skipSpaces();
            continue;
        }

        // identifier (starts with letter or underscore)
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            size_t start = i;
            ++i;
            while (i < n && (std::isalnum(static_cast<unsigned char>(expr[i])) || expr[i] == '_')) ++i;
            string ident = expr.substr(start, i - start);
            if (ident == "true" || ident == "false") {
                Token t;
                t.type = TokenType::Number;
                t.value = ident == "true";
                t.text = ident;
                t.pos = start;
                out->push_back(std::move(t));
                skipSpaces();
                continue;
            }
            if (ident == "clog2") {
                size_t lookahead = i;
                while (lookahead < n && std::isspace(static_cast<unsigned char>(expr[lookahead]))) ++lookahead;
                if (lookahead < n && expr[lookahead] == '(') {
                    Token t;
                    t.type = TokenType::Log2;
                    t.text = ident;
                    t.pos = start;
                    out->push_back(std::move(t));
                    skipSpaces();
                    continue;
                }
            }
            Token t; t.type = TokenType::Identifier; t.text = std::move(ident); t.pos = start;
            out->push_back(std::move(t));
            skipSpaces();
            continue;
        }

        // operators and punctuation
        // handle two-char operators first
        if (c == '<') {
            if (i + 1 < n && expr[i+1] == '<') { out->push_back(Token{TokenType::Shl, i, "<<", 0}); i += 2; }
            else if (i + 1 < n && expr[i+1] == '=') { out->push_back(Token{TokenType::Le, i, "<=", 0}); i += 2; }
            else { out->push_back(Token{TokenType::Lt, i, "<", 0}); ++i; }
            skipSpaces(); continue;
        }
        if (c == '>') {
            if (i + 1 < n && expr[i+1] == '>') { out->push_back(Token{TokenType::Shr, i, ">>", 0}); i += 2; }
            else if (i + 1 < n && expr[i+1] == '=') { out->push_back(Token{TokenType::Ge, i, ">=", 0}); i += 2; }
            else { out->push_back(Token{TokenType::Gt, i, ">", 0}); ++i; }
            skipSpaces(); continue;
        }
        if (c == '=') {
            if (i + 1 < n && expr[i+1] == '=') { out->push_back(Token{TokenType::Eq, i, "==", 0}); i += 2; skipSpaces(); continue; }
            // single '=' is not a valid operator in expressions here
            err = string("Unexpected token '='") ; errpos = static_cast<uint32_t>(i); return nullptr;
        }
        if (c == '!') {
            if (i + 1 < n && expr[i+1] == '=') { out->push_back(Token{TokenType::Neq, i, "!=", 0}); i += 2; }
            else { out->push_back(Token{TokenType::LNot, i, "!", 0}); ++i; }
            skipSpaces(); continue;
        }
        if (c == '&') {
            if (i + 1 < n && expr[i+1] == '&') { out->push_back(Token{TokenType::LAnd, i, "&&", 0}); i += 2; }
            else { out->push_back(Token{TokenType::BAnd, i, "&", 0}); ++i; }
            skipSpaces(); continue;
        }
        if (c == '|') {
            if (i + 1 < n && expr[i+1] == '|') { out->push_back(Token{TokenType::LOr, i, "||", 0}); i += 2; }
            else { out->push_back(Token{TokenType::BOr, i, "|", 0}); ++i; }
            skipSpaces(); continue;
        }
        if (c == '?') { out->push_back(Token{TokenType::Question, i, "?", 0}); ++i; skipSpaces(); continue; }
        if (c == ':') { out->push_back(Token{TokenType::Colon, i, ":", 0}); ++i; skipSpaces(); continue; }
        if (c == '(') { out->push_back(Token{TokenType::LParen, i, "(", 0}); ++i; skipSpaces(); continue; }
        if (c == ')') { out->push_back(Token{TokenType::RParen, i, ")", 0}); ++i; skipSpaces(); continue; }
        if (c == '@') { out->push_back(Token{TokenType::Log2, i, "@", 0}); ++i; skipSpaces(); continue; }
        if (c == '~') { out->push_back(Token{TokenType::BNot, i, "~", 0}); ++i; skipSpaces(); continue; }
        if (c == '*') { out->push_back(Token{TokenType::Mul, i, "*", 0}); ++i; skipSpaces(); continue; }
        if (c == '/') { out->push_back(Token{TokenType::Div, i, "/", 0}); ++i; skipSpaces(); continue; }
        if (c == '%') { out->push_back(Token{TokenType::Mod, i, "%", 0}); ++i; skipSpaces(); continue; }
        if (c == '+') { out->push_back(Token{TokenType::Add, i, "+", 0}); ++i; skipSpaces(); continue; }
        if (c == '-') {
            if (out->empty() ||
                out->back().type == TokenType::LParen ||
                out->back().type == TokenType::Log2 ||
                out->back().type == TokenType::BNot ||
                out->back().type == TokenType::LNot ||
                out->back().type == TokenType::UMinus ||
                out->back().type == TokenType::Mul ||
                out->back().type == TokenType::Div ||
                out->back().type == TokenType::Mod ||
                out->back().type == TokenType::Add ||
                out->back().type == TokenType::Sub ||
                out->back().type == TokenType::Shl ||
                out->back().type == TokenType::Shr ||
                out->back().type == TokenType::Lt ||
                out->back().type == TokenType::Le ||
                out->back().type == TokenType::Gt ||
                out->back().type == TokenType::Ge ||
                out->back().type == TokenType::Eq ||
                out->back().type == TokenType::Neq ||
                out->back().type == TokenType::BAnd ||
                out->back().type == TokenType::BXor ||
                out->back().type == TokenType::BOr ||
                out->back().type == TokenType::LAnd ||
                out->back().type == TokenType::LOr ||
                out->back().type == TokenType::Question ||
                out->back().type == TokenType::Colon) {
                // unary minus
                out->push_back(Token{TokenType::UMinus, i, "-", 0});
            } else {
                // binary minus
                out->push_back(Token{TokenType::Sub, i, "-", 0});
            }
            ++i;
            skipSpaces();
            continue;
        }
        if (c == '^') { out->push_back(Token{TokenType::BXor, i, "^", 0}); ++i; skipSpaces(); continue; }

        // unknown char
        err = string("Unexpected character: ") + c;
        errpos = static_cast<uint32_t>(i);
        return nullptr;
    }

    // push End token
    out->push_back(Token{TokenType::End, i, "", 0});
    return out;
}

unique_ptr<ASTNode> parseConfigValueExpression(const vector<Token> &tokens, uint32_t &errpos, string &err) {
    err.clear(); errpos = 0;
    size_t idx = 0;
    const size_t n = tokens.size();

    auto current = [&]() -> const Token& {
        if (idx < n) return tokens[idx];
        static Token endt{TokenType::End, 0, string(), 0};
        return endt;
    };

    std::function<unique_ptr<ASTNode>()> parseExpression;

    // forward declarations for precedence levels
    std::function<unique_ptr<ASTNode>()> parsePrimary;
    std::function<unique_ptr<ASTNode>()> parseUnary;
    std::function<unique_ptr<ASTNode>()> parseMulDiv;
    std::function<unique_ptr<ASTNode>()> parseAddSub;
    std::function<unique_ptr<ASTNode>()> parseShift;
    std::function<unique_ptr<ASTNode>()> parseRelational;
    std::function<unique_ptr<ASTNode>()> parseEquality;
    std::function<unique_ptr<ASTNode>()> parseBitAnd;
    std::function<unique_ptr<ASTNode>()> parseBitXor;
    std::function<unique_ptr<ASTNode>()> parseBitOr;
    std::function<unique_ptr<ASTNode>()> parseLogicalAnd;
    std::function<unique_ptr<ASTNode>()> parseLogicalOr;

    parsePrimary = [&]() -> unique_ptr<ASTNode> {
        const Token &t = current();
        if (t.type == TokenType::Number) {
            auto node = make_unique<ASTNode>();
            node->type = NodeType::Number;
            node->value = t.value;
            node->pos = t.pos;
            ++idx;
            return node;
        }
        if (t.type == TokenType::Identifier) {
            auto node = make_unique<ASTNode>();
            node->type = NodeType::Identifier;
            node->name = t.text;
            node->pos = t.pos;
            ++idx;
            return node;
        }
        if (t.type == TokenType::LParen) {
            ++idx;
            auto node = parseExpression();
            if (!node) return nullptr;
            if (current().type != TokenType::RParen) {
                err = string("Expected ')' "); errpos = static_cast<uint32_t>(idx); return nullptr;
            }
            ++idx;
            return node;
        }
        // unexpected token
        err = string("Unexpected token at primary: ") + t.text;
        errpos = static_cast<uint32_t>(idx);
        return nullptr;
    };

    parseUnary = [&]() -> unique_ptr<ASTNode> {
        const Token &t = current();
        if (t.type == TokenType::Log2 || t.type == TokenType::BNot || t.type == TokenType::LNot || t.type == TokenType::UMinus) {
            TokenType op = t.type;
            ++idx;
            auto operand = parseUnary();
            if (!operand) return nullptr;
            auto node = make_unique<ASTNode>();
            node->type = NodeType::UnaryOp;
            node->op = op;
            node->left = std::move(operand);
            node->pos = t.pos;
            return node;
        }
        return parsePrimary();
    };

    parseMulDiv = [&]() -> unique_ptr<ASTNode> {
        auto left = parseUnary(); if (!left) return nullptr;
        while (true) {
            TokenType op = TokenType::End;
            const Token &t = current();
            if (t.type == TokenType::Mul) op = TokenType::Mul;
            else if (t.type == TokenType::Div) op = TokenType::Div;
            else if (t.type == TokenType::Mod) op = TokenType::Mod;
            else break;
            ++idx;
            auto right = parseUnary(); if (!right) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            auto node = make_unique<ASTNode>(); node->type = NodeType::BinaryOp; node->op = op; node->left = std::move(left); node->right = std::move(right); node->pos = t.pos; left = std::move(node);
        }
        return left;
    };

    parseAddSub = [&]() -> unique_ptr<ASTNode> {
        auto left = parseMulDiv(); if (!left) return nullptr;
        while (true) {
            TokenType op = TokenType::End;
            const Token &t = current();
            if (t.type == TokenType::Add) op = TokenType::Add;
            else if (t.type == TokenType::Sub) op = TokenType::Sub;
            else break;
            ++idx;
            auto right = parseMulDiv(); if (!right) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            auto node = make_unique<ASTNode>(); node->type = NodeType::BinaryOp; node->op = op; node->left = std::move(left); node->right = std::move(right); node->pos = t.pos; left = std::move(node);
        }
        return left;
    };

    parseShift = [&]() -> unique_ptr<ASTNode> {
        auto left = parseAddSub(); if (!left) return nullptr;
        while (true) {
            TokenType op = TokenType::End; const Token &t = current();
            if (t.type == TokenType::Shl) op = TokenType::Shl;
            else if (t.type == TokenType::Shr) op = TokenType::Shr;
            else break;
            ++idx;
            auto right = parseAddSub(); if (!right) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            auto node = make_unique<ASTNode>(); node->type = NodeType::BinaryOp; node->op = op; node->left = std::move(left); node->right = std::move(right); node->pos = t.pos; left = std::move(node);
        }
        return left;
    };

    parseRelational = [&]() -> unique_ptr<ASTNode> {
        auto left = parseShift(); if (!left) return nullptr;
        while (true) {
            TokenType op = TokenType::End; const Token &t = current();
            if (t.type == TokenType::Lt) op = TokenType::Lt;
            else if (t.type == TokenType::Le) op = TokenType::Le;
            else if (t.type == TokenType::Gt) op = TokenType::Gt;
            else if (t.type == TokenType::Ge) op = TokenType::Ge;
            else break;
            ++idx;
            auto right = parseShift(); if (!right) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            auto node = make_unique<ASTNode>(); node->type = NodeType::BinaryOp; node->op = op; node->left = std::move(left); node->right = std::move(right); node->pos = t.pos; left = std::move(node);
        }
        return left;
    };

    parseEquality = [&]() -> unique_ptr<ASTNode> {
        auto left = parseRelational(); if (!left) return nullptr;
        while (true) {
            TokenType op = TokenType::End; const Token &t = current();
            if (t.type == TokenType::Eq) op = TokenType::Eq;
            else if (t.type == TokenType::Neq) op = TokenType::Neq;
            else break;
            ++idx;
            auto right = parseRelational(); if (!right) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            auto node = make_unique<ASTNode>(); node->type = NodeType::BinaryOp; node->op = op; node->left = std::move(left); node->right = std::move(right); node->pos = t.pos; left = std::move(node);
        }
        return left;
    };

    parseBitAnd = [&]() -> unique_ptr<ASTNode> {
        auto left = parseEquality(); if (!left) return nullptr;
        while (current().type == TokenType::BAnd) {
            size_t tpos = current().pos;
            TokenType op = TokenType::BAnd; ++idx; auto right = parseEquality(); if (!right) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            auto node = make_unique<ASTNode>(); node->type = NodeType::BinaryOp; node->op = op; node->left = std::move(left); node->right = std::move(right); node->pos = tpos; left = std::move(node);
        }
        return left;
    };

    parseBitXor = [&]() -> unique_ptr<ASTNode> {
        auto left = parseBitAnd(); if (!left) return nullptr;
        while (current().type == TokenType::BXor) {
            size_t tpos = current().pos;
            TokenType op = TokenType::BXor; ++idx; auto right = parseBitAnd(); if (!right) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            auto node = make_unique<ASTNode>(); node->type = NodeType::BinaryOp; node->op = op; node->left = std::move(left); node->right = std::move(right); node->pos = tpos; left = std::move(node);
        }
        return left;
    };

    parseBitOr = [&]() -> unique_ptr<ASTNode> {
        auto left = parseBitXor(); if (!left) return nullptr;
        while (current().type == TokenType::BOr) {
            size_t tpos = current().pos;
            TokenType op = TokenType::BOr; ++idx; auto right = parseBitXor(); if (!right) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            auto node = make_unique<ASTNode>(); node->type = NodeType::BinaryOp; node->op = op; node->left = std::move(left); node->right = std::move(right); node->pos = tpos; left = std::move(node);
        }
        return left;
    };

    parseLogicalAnd = [&]() -> unique_ptr<ASTNode> {
        auto left = parseBitOr(); if (!left) return nullptr;
        while (current().type == TokenType::LAnd) {
            size_t tpos = current().pos;
            TokenType op = TokenType::LAnd; ++idx; auto right = parseBitOr(); if (!right) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            auto node = make_unique<ASTNode>(); node->type = NodeType::BinaryOp; node->op = op; node->left = std::move(left); node->right = std::move(right); node->pos = tpos; left = std::move(node);
        }
        return left;
    };

    parseLogicalOr = [&]() -> unique_ptr<ASTNode> {
        auto left = parseLogicalAnd(); if (!left) return nullptr;
        while (current().type == TokenType::LOr) {
            size_t tpos = current().pos;
            TokenType op = TokenType::LOr; ++idx; auto right = parseLogicalAnd(); if (!right) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            auto node = make_unique<ASTNode>(); node->type = NodeType::BinaryOp; node->op = op; node->left = std::move(left); node->right = std::move(right); node->pos = tpos; left = std::move(node);
        }
        return left;
    };

    parseExpression = [&]() -> unique_ptr<ASTNode> {
        // conditional ?: is right-associative and has lowest precedence
        auto cond = parseLogicalOr(); if (!cond) return nullptr;
        if (current().type == TokenType::Question) {
            size_t qpos = current().pos;
            ++idx;
            auto then_branch = parseExpression(); if (!then_branch) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            if (current().type != TokenType::Colon) { err = string("Expected ':' in conditional"); errpos = static_cast<uint32_t>(idx); return nullptr; }
            ++idx;
            auto else_branch = parseExpression(); if (!else_branch) { errpos = static_cast<uint32_t>(idx); return nullptr; }
            auto node = make_unique<ASTNode>(); node->type = NodeType::Conditional; node->cond = std::move(cond); node->then_branch = std::move(then_branch); node->else_branch = std::move(else_branch); node->pos = qpos; return node;
        }
        return cond;
    };

    auto root = parseExpression();
    if (!root) return nullptr;
    if (current().type != TokenType::End) {
        err = string("Unexpected token after expression: ") + current().text;
        errpos = static_cast<uint32_t>(idx);
        return nullptr;
    }
    return root;
}

ConfigRealValue evaluateConfigValueExpression(const ASTNode &node, uint32_t &errpos, string &err,
                                             const Lookup &lookup) {
    err.clear(); errpos = 0;
    auto overflow = [&]() -> ConfigRealValue {
        errpos = node.pos;
        err = "E_CONSTRAINT: signed 64-bit expression overflow";
        return 0;
    };
    switch (node.type) {
        case NodeType::Number:
            return node.value;
        case NodeType::Identifier: {
            if (lookup) return lookup(node.name);
            err = string("Undefined identifier: ") + node.name;
            errpos = node.pos;
            return 0;
        }
        case NodeType::UnaryOp: {
            ConfigRealValue operand = evaluateConfigValueExpression(*node.left, errpos, err, lookup);
            if (!err.empty()) return 0;
            switch (node.op) {
                case TokenType::Log2:
                    if (operand <= 0) {
                        err = string("E_CONSTRAINT: Log2 of zero or negative number is undefined");
                        errpos = node.pos;
                        return 0;
                    }
                    {
                        ConfigRealValue value = operand - 1;
                        ConfigRealValue result = 0;
                        while (value > 0) {
                            value >>= 1;
                            ++result;
                        }
                        return result;
                    }
                case TokenType::BNot:
                    return ~operand;
                case TokenType::LNot:
                    return operand == 0 ? 1 : 0;
                case TokenType::UMinus:
                    if (operand == INT64_MIN) return overflow();
                    return -operand;
                default:
                    err = string("Invalid unary operator");
                    errpos = node.pos;
                    return 0;
            }
        }
        case NodeType::BinaryOp: {
            ConfigRealValue left = evaluateConfigValueExpression(*node.left, errpos, err, lookup);
            if (!err.empty()) return 0;
            if (node.op == TokenType::LAnd && left == 0) return 0;
            if (node.op == TokenType::LOr && left != 0) return 1;
            ConfigRealValue result;
            ConfigRealValue right = evaluateConfigValueExpression(*node.right, errpos, err, lookup);
            if (!err.empty()) return 0;
            switch (node.op) {
                case TokenType::Add:
                    if (__builtin_add_overflow(left, right, &result)) return overflow();
                    return result;
                case TokenType::Sub:
                    if (__builtin_sub_overflow(left, right, &result)) return overflow();
                    return result;
                case TokenType::Mul:
                    if (__builtin_mul_overflow(left, right, &result)) return overflow();
                    return result;
                case TokenType::Div:
                    if (right == 0) {
                        err = string("E_CONSTRAINT: Division by zero");
                        errpos = node.pos;
                        return 0;
                    }
                    if (left == INT64_MIN && right == -1) return overflow();
                    return left / right;
                case TokenType::Mod:
                    if (right == 0) {
                        err = string("E_CONSTRAINT: Modulo by zero");
                        errpos = node.pos;
                        return 0;
                    }
                    if (left == INT64_MIN && right == -1) return overflow();
                    return left % right;
                case TokenType::Shl:
                    if (right < 0 || right >= 64) return overflow();
                    if (__builtin_mul_overflow(left, __int128{1} << right, &result)) return overflow();
                    return result;
                case TokenType::Shr:
                    if (right < 0 || right >= 64) return overflow();
                    return left >> right;
                case TokenType::Lt:
                    return left < right ? 1 : 0;
                case TokenType::Le:
                    return left <= right ? 1 : 0;
                case TokenType::Gt:
                    return left > right ? 1 : 0;
                case TokenType::Ge:
                    return left >= right ? 1 : 0;
                case TokenType::Eq:
                    return left == right ? 1 : 0;
                case TokenType::Neq:
                    return left != right ? 1 : 0;
                case TokenType::BAnd:
                    return left & right;
                case TokenType::BXor:
                    return left ^ right;
                case TokenType::BOr:
                    return left | right;
                case TokenType::LAnd:
                    return (left != 0 && right != 0) ? 1 : 0;
                case TokenType::LOr:
                    return (left != 0 || right != 0) ? 1 : 0;
                default:
                    err = string("Invalid binary operator");
                    errpos = node.pos;
                    return 0;
            }
        }
        case NodeType::Conditional: {
            ConfigRealValue cond = evaluateConfigValueExpression(*node.cond, errpos, err, lookup);
            if (!err.empty()) return 0;
            if (cond != 0) {
                return evaluateConfigValueExpression(*node.then_branch, errpos, err, lookup);
            } else {
                return evaluateConfigValueExpression(*node.else_branch, errpos, err, lookup);
            }
        }
        default:
            err = string("Invalid AST node type");
            errpos = node.pos;
            return 0;
    }
}

unique_ptr<vector<ConfigName>> parseReferencedIdentifier(const string &valuestr, uint32_t &errpos, string &err) {
    auto tokens = tokenizeConfigValueExpression(valuestr, errpos, err);
    if (!tokens) return nullptr;
    auto ast = parseConfigValueExpression(*tokens, errpos, err);
    if (!ast) return nullptr;
    auto out = make_unique<vector<ConfigName>>();
    for (const auto &t : *tokens) {
        if (t.type == TokenType::Identifier) {
            out->push_back(t.text);
        }
    }
    return out;
}


} // namespace config_parser
