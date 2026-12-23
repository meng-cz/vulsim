// MIT License

// Copyright (c) 2025 Meng Chengzhen, in Shandong University

// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:

// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.

// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once

#include <algorithm>
#include <cassert>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <span>
#include <vector>

/**
 * 工作流程为：
（1）构造后进入注册阶段，提供函数接口registe，用于以一个信号名和信号宽度注册一个待记录的信号，返回一个uint32_t类型的信号ID。
（2）注册完成后，提供函数接口init，接受文件名、周期时间、写文件间隔参数，进入记录阶段。
（3）在记录阶段，提供函数接口record，接受一个信号ID和一个uint64_t信号值（宽度小于等于64）或span<const uint64_t>信号值（宽度大于64），并保留vector<uint64_t>兼容接口，记录该信号在当前时间点的变化。
（4）在记录阶段，提供函数接口commit，表示当前周期结束，所有在当前周期内记录的信号变化将确定并提交入缓冲区。如果给出了写文件间隔参数，并且当前周期数达到了写文件间隔的倍数，则将缓冲区中的内容写入vcd文件。
（5）提供函数接口close，结束记录阶段，关闭文件并清理资源。
 */

#include "trace.hpp"

class GlobalVCDRecord {
public:
    GlobalVCDRecord() = default;

    ~GlobalVCDRecord() {
        try {
            close();
        } catch (...) {
        }
    }

    uint32_t registe(const std::string &signal_name, uint32_t signal_width, bool transaction = false) {
        ensure_state(State::Registering, "registe");
        if (signal_name.empty()) {
            throw std::runtime_error("Signal name cannot be empty");
        }
        if (signal_width == 0) {
            throw std::runtime_error("Signal width must be greater than 0");
        }

        const uint32_t id = static_cast<uint32_t>(signals_.size());
        signals_.push_back(SignalInfo{signal_name, signal_width, make_vcd_id(id), transaction});
        auto &sig = signals_.back();
        if (signal_width > 64) sig.words.resize((signal_width - 1) / 64 + 1);
        // Even a port that is never called has a known first sample.
        if (transaction) mark_changed(id, sig);
        return id;
    }

    void set_break_history_cycles(uint64_t cycle_count) {
        ensure_state(State::Registering, "set_break_history_cycles");
        if (!cycle_count) throw std::runtime_error("Breakpoint history must be positive");
        break_history_cycles_ = cycle_count;
    }

    void add_break_point(const std::vector<TraceBreakConditionSpec> &conditions, const std::string &expr_text) {
        ensure_state(State::Registering, "add_break_point");
        if (conditions.empty()) {
            throw std::runtime_error("Breakpoint must contain at least one condition");
        }

        BreakPoint bp;
        bp.expr_text = expr_text;
        for (const auto &cond_spec : conditions) {
            if (cond_spec.signal_name.empty()) {
                throw std::runtime_error("Breakpoint condition signal name cannot be empty");
            }
            auto it = std::find_if(signals_.begin(), signals_.end(), [&](const SignalInfo &sig) {
                return sig.name == cond_spec.signal_name;
            });
            if (it == signals_.end()) {
                throw std::runtime_error("Breakpoint signal is not registered for tracing: " + cond_spec.signal_name);
            }
            if (cond_spec.expected_bits.size() != it->width) {
                throw std::runtime_error(
                    "Breakpoint expected value width does not match traced signal width: " + cond_spec.signal_name
                );
            }
            bp.conditions.push_back(BreakCondition{
                static_cast<uint32_t>(std::distance(signals_.begin(), it)),
                cond_spec.expected_bits,
                cond_spec.comparison,
                cond_spec.is_signed,
                cond_spec.require_sample
            });
        }
        break_points_.push_back(std::move(bp));
    }

    void init(const std::string &filename, uint64_t cycle_time, uint64_t write_interval) {
        ensure_state(State::Registering, "init");
        if (signals_.empty()) {
            throw std::runtime_error("No signals registered before init");
        }
        if (filename.empty()) {
            throw std::runtime_error("VCD filename cannot be empty");
        }
        if (cycle_time == 0) {
            throw std::runtime_error("Cycle time must be greater than 0");
        }

        cycle_time_ = cycle_time;
        write_interval_ = write_interval;
        cycle_count_ = 0;
        buffer_.clear();
        history_.clear();
        breakpoint_mode_ = !break_points_.empty();

        if (breakpoint_mode_) {
            history_base_.resize(signals_.size());
        } else {
            ofs_.open(filename, std::ios::out | std::ios::trunc);
            if (!ofs_.is_open()) {
                throw std::runtime_error("Failed to open VCD file: " + filename);
            }
            write_header(ofs_, {});
        }
        state_ = State::Recording;
    }

    void record(uint32_t signal_id, uint64_t signal_value) {
        ensure_state(State::Recording, "record");
        SignalInfo &sig = get_signal(signal_id);
        if (sig.width > 64) {
            throw std::runtime_error("Signal width > 64 requires vector<uint64_t> overload");
        }

        if (sig.width < 64) {
            const uint64_t mask = (1ULL << sig.width) - 1ULL;
            if ((signal_value & ~mask) != 0) {
                throw std::runtime_error("Signal value exceeds declared width");
            }
        }

        sample(signal_id, sig);
        if (sig.scalar != signal_value || !sig.last_bits) {
            sig.scalar = signal_value;
            mark_changed(signal_id, sig);
        }
    }

    void record(uint32_t signal_id, const std::vector<uint64_t> &signal_value) {
        record(signal_id, std::span<const uint64_t>(signal_value));
    }

    void record(uint32_t signal_id, std::span<const uint64_t> signal_value) {
        ensure_state(State::Recording, "record");
        SignalInfo &sig = get_signal(signal_id);
        const size_t count = (sig.width - 1) / 64 + 1;
        if (signal_value.size() < count)
            throw std::runtime_error("Insufficient vector<uint64_t> words for signal width");
        for (auto word : signal_value.subspan(count))
            if (word) throw std::runtime_error("High words contain non-zero bits beyond declared width");
        const auto used = sig.width % 64;
        if (used && (signal_value[count-1] >> used))
            throw std::runtime_error("Signal value exceeds declared width");
        if (count == 1) return record(signal_id, signal_value.front());
        sample(signal_id, sig);
        if (!sig.last_bits || !std::equal(sig.words.begin(), sig.words.end(), signal_value.begin())) {
            std::copy_n(signal_value.begin(), count, sig.words.begin());
            mark_changed(signal_id, sig);
        }
    }

    void discard_transactions() {
        ensure_state(State::Recording, "discard_transactions");
        for (auto id : active_) {
            signals_[id].sampled = false;
            clear_transaction(id);
        }
        active_.clear();
    }

    void commit() {
        ensure_state(State::Recording, "commit");
        ++cycle_count_;
        // A transaction is a one-cycle pulse. Only the previous cycle's active ports
        // can need clearing, including when their local clock has stopped.
        for (auto id : previous_)
            if (!signals_[id].sampled) clear_transaction(id);

        if (breakpoint_mode_) {
            if (history_.size() == break_history_cycles_) {
                for (auto &[id, bits] : history_.front().changes)
                    history_base_[id] = std::move(bits);
                history_.pop_front();
            }
            history_.push_back({cycle_count_, {}});
        }
        bool timestamp = false;
        for (auto id : changed_) {
            auto &sig = signals_[id];
            sig.changed = false;
            // A second write may have restored the committed value.
            if (!update_bits(sig)) continue;
            if (breakpoint_mode_) {
                history_.back().changes.emplace_back(id, *sig.last_bits);
            } else {
                if (!timestamp) {
                    char digits[20]; // Decimal uint64_t, without a terminator.
                    const auto end = std::to_chars(digits, digits + sizeof digits, cycle_count_ * cycle_time_).ptr;
                    buffer_ += '#';
                    buffer_.append(digits, static_cast<std::size_t>(end - digits));
                    buffer_ += '\n';
                    timestamp = true;
                }
                append_value_change(buffer_, sig, *sig.last_bits);
            }
        }
        changed_.clear();
        if (breakpoint_mode_) handle_breakpoints_if_hit();
        else if (write_interval_ && cycle_count_ % write_interval_ == 0) flush_buffer();

        for (auto id : active_) signals_[id].sampled = false;
        previous_.swap(active_);
        active_.clear();
    }

    void close() {
        if (state_ == State::Closed) {
            return;
        }

        if (state_ == State::Recording) {
            if (!breakpoint_mode_) {
                flush_buffer();
            }
            if (ofs_.is_open()) {
                ofs_.flush();
                ofs_.close();
            }
        }

        signals_.clear();
        changed_.clear();
        previous_.clear();
        active_.clear();
        history_base_.clear();
        buffer_.clear();
        cycle_time_ = 0;
        write_interval_ = 0;
        cycle_count_ = 0;
        break_history_cycles_ = 64;
        breakpoint_mode_ = false;
        history_.clear();
        break_points_.clear();
        state_ = State::Closed;
    }

private:
    enum class State {
        Registering,
        Recording,
        Closed,
    };

    struct SignalInfo {
        std::string name;
        uint32_t width;
        std::string vcd_id;
        bool transaction;
        bool sampled = false;
        bool changed = false;
        uint64_t scalar = 0;
        std::vector<uint64_t> words{};
        std::optional<std::string> last_bits{};
    };

    void sample(uint32_t id, SignalInfo &sig) {
        if (sig.transaction && !sig.sampled) {
            active_.push_back(id);
            sig.sampled = true;
        }
    }

    void mark_changed(uint32_t id, SignalInfo &sig) {
        if (!sig.changed) {
            changed_.push_back(id);
            sig.changed = true;
        }
    }

    void clear_transaction(uint32_t id) {
        auto &sig = signals_[id];
        if (!sig.scalar && std::all_of(sig.words.begin(), sig.words.end(), [](auto word) { return !word; })) return;
        sig.scalar = 0;
        std::fill(sig.words.begin(), sig.words.end(), 0);
        mark_changed(id, sig);
    }

    struct BreakCondition {
        uint32_t signal_id;
        std::string expected_bits;
        std::string comparison;
        bool is_signed;
        bool require_sample;
    };

    struct BreakPoint {
        std::string expr_text;
        std::vector<BreakCondition> conditions;
        bool last_eval_true = false;
        bool suppress_until_false = false;
    };

    struct CycleFrame {
        uint64_t cycle_index;
        std::vector<std::pair<uint32_t, std::string>> changes;
    };

private:
    SignalInfo &get_signal(uint32_t signal_id) {
        if (signal_id >= signals_.size()) {
            throw std::runtime_error("Invalid signal id");
        }
        return signals_[signal_id];
    }

    void ensure_state(State expected, const char *api_name) const {
        if (state_ != expected) {
            throw std::runtime_error(std::string("Invalid state for ") + api_name);
        }
    }

    void flush_buffer() {
        if (!ofs_.is_open()) {
            throw std::runtime_error("VCD file is not open");
        }
        if (!buffer_.empty()) {
            ofs_ << buffer_;
            ofs_.flush();
            if (!ofs_) throw std::runtime_error("Failed to write VCD data");
            buffer_.clear();
        }
    }

    std::string make_vcd_id(uint32_t idx) const {
        // Use printable ASCII [33, 126], base-94 encoding.
        std::string out;
        uint32_t v = idx;
        do {
            const uint32_t digit = v % 94U;
            out.push_back(static_cast<char>(33 + digit));
            v /= 94U;
        } while (v != 0);
        return out;
    }

    static bool update_bits(SignalInfo &sig) {
        // Reuse the committed digits. NUL differs from both valid digits, so
        // the first sample is emitted even for an all-zero signal.
        if (!sig.last_bits) sig.last_bits.emplace(sig.width, '\0');
        auto *dest = sig.last_bits->data() + sig.width;
        bool changed = false;
        // Words are least-significant first, VCD digits most-significant first.
        for (uint32_t start = 0; start < sig.width; ) {
            auto word = sig.width <= 64 ? sig.scalar : sig.words[start / 64];
            const auto count = std::min<uint32_t>(64, sig.width - start);
            for (uint32_t i = 0; i < count; ++i) {
                const char digit = '0' + (word & 1U);
                --dest;
                changed |= *dest != digit;
                *dest = digit;
                word >>= 1;
            }
            start += count;
        }
        return changed;
    }

    static void append_value_change(std::string &out, const SignalInfo &sig, const std::string &bits) {
        if (sig.width == 1) {
            out += bits.front();
        } else {
            out += 'b';
            out += bits;
            out += ' ';
        }
        out += sig.vcd_id;
        out += '\n';
    }

    bool break_point_is_true(const BreakPoint &bp) const {
        for (const auto &cond : bp.conditions) {
            const SignalInfo &sig = signals_.at(cond.signal_id);
            if (!sig.last_bits || (cond.require_sample && !sig.sampled)) return false;
            const auto &bits = *sig.last_bits;
            int order = bits.compare(cond.expected_bits);
            if (cond.is_signed && bits.front() != cond.expected_bits.front())
                order = bits.front() == '1' ? -1 : 1;
            const auto &op = cond.comparison;
            if (!(op == "==" ? order == 0 : op == "!=" ? order != 0 :
                  op == "<" ? order < 0 : op == "<=" ? order <= 0 :
                  op == ">" ? order > 0 : op == ">=" && order >= 0)) return false;
        }
        return true;
    }

    void suppress_currently_true_breakpoints() {
        for (auto &bp : break_points_) {
            const bool cur_true = break_point_is_true(bp);
            if (cur_true) {
                bp.suppress_until_false = true;
            }
            bp.last_eval_true = cur_true;
        }
    }

    void handle_breakpoints_if_hit() {
        std::vector<size_t> matched_indices;
        for (size_t i = 0; i < break_points_.size(); ++i) {
            auto &bp = break_points_[i];
            const bool cur_true = break_point_is_true(bp);
            if (!cur_true) {
                bp.suppress_until_false = false;
                bp.last_eval_true = false;
                continue;
            }
            if (!bp.last_eval_true && !bp.suppress_until_false) {
                matched_indices.push_back(i);
            }
            bp.last_eval_true = true;
        }
        if (matched_indices.empty()) {
            return;
        }

        std::cout << "\n[Breakpoint] Hit at cycle " << cycle_count_ << ":\n";
        for (const auto idx : matched_indices) {
            std::cout << "  " << break_points_[idx].expr_text << "\n";
        }

        while (true) {
            std::cout << "[Breakpoint] Choose action: (d)ump buffered waveform, (c)ontinue, (q)uit: ";
            std::string choice;
            if (!std::getline(std::cin, choice)) {
                choice = "q";
            }
            if (choice.empty()) continue;
            const char ch = choice[0];
            if (ch == 'd' || ch == 'D') {
                std::cout << "[Breakpoint] Output VCD file path [default: " << default_break_dump_path() << "]: ";
                std::string outpath;
                if (!std::getline(std::cin, outpath)) {
                    outpath.clear();
                }
                if (outpath.empty()) {
                    outpath = default_break_dump_path();
                }
                dump_break_history(outpath);
                std::cout << "[Breakpoint] Waveform written to " << outpath << "\n";
                continue;
            }
            if (ch == 'c' || ch == 'C') {
                suppress_currently_true_breakpoints();
                return;
            }
            if (ch == 'q' || ch == 'Q') {
                close();
                std::exit(0);
            }
        }
    }

    std::vector<std::string> split_signal_path(const std::string &name) const {
        std::vector<std::string> parts;
        std::string cur;
        for (size_t i = 0; i < name.size(); ++i) {
            if (i + 1 < name.size() && name[i] == ':' && name[i + 1] == ':') {
                if (!cur.empty()) {
                    parts.push_back(cur);
                    cur.clear();
                }
                ++i;
                continue;
            }
            if (name[i] == '.') {
                if (!cur.empty()) {
                    parts.push_back(cur);
                    cur.clear();
                }
                continue;
            }
            cur.push_back(name[i]);
        }
        if (!cur.empty()) {
            parts.push_back(cur);
        }
        return parts;
    }

    struct ScopeNode {
        std::map<std::string, ScopeNode> children;
        std::vector<const SignalInfo *> signals;
    };

    void emit_scope_tree(std::ostream &os, const ScopeNode &node) {
        // Signals inside the same scope are emitted in lexical order.
        std::vector<const SignalInfo *> sorted_signals = node.signals;
        std::sort(sorted_signals.begin(), sorted_signals.end(),
            [](const SignalInfo *a, const SignalInfo *b) {
                if (a->name != b->name) {
                    return a->name < b->name;
                }
                return a->vcd_id < b->vcd_id;
            });

        for (const auto *sig : sorted_signals) {
            const std::vector<std::string> parts = split_signal_path(sig->name);
            const std::string leaf = parts.empty() ? sig->name : parts.back();
            os << "$var wire " << sig->width << " " << sig->vcd_id << " " << leaf << " $end\n";
        }

        for (const auto &entry : node.children) {
            os << "$scope module " << entry.first << " $end\n";
            emit_scope_tree(os, entry.second);
            os << "$upscope $end\n";
        }
    }

    void write_header(std::ostream &os, const std::vector<std::optional<std::string>> &initial_values) {
        std::time_t now = std::time(nullptr);
        std::tm tm_now;
#ifdef _WIN32
        localtime_s(&tm_now, &now);
#else
        localtime_r(&now, &tm_now);
#endif

        os << "$date\n";
        os << "  " << std::put_time(&tm_now, "%Y-%m-%d %H:%M:%S") << "\n";
        os << "$end\n";
        os << "$version\n";
        os << "  GlobalVCDRecord\n";
        os << "$end\n";
        os << "$timescale 1ns $end\n";
        os << "$scope module logic $end\n";

        ScopeNode root;
        for (const auto &sig : signals_) {
            std::vector<std::string> parts = split_signal_path(sig.name);
            if (parts.empty()) {
                root.signals.push_back(&sig);
                continue;
            }

            ScopeNode *node = &root;
            for (size_t i = 0; i + 1 < parts.size(); ++i) {
                node = &node->children[parts[i]];
            }
            node->signals.push_back(&sig);
        }
        emit_scope_tree(os, root);

        os << "$upscope $end\n";
        os << "$enddefinitions $end\n";
        os << "$dumpvars\n";
        for (size_t i = 0; i < signals_.size(); ++i) {
            const auto &sig = signals_[i];
            if (i >= initial_values.size() || !initial_values[i]) {
                if (sig.width == 1) {
                    os << "x" << sig.vcd_id << "\n";
                } else {
                    os << "b" << std::string(sig.width, 'x') << " " << sig.vcd_id << "\n";
                }
            } else if (sig.width == 1) {
                os << initial_values[i]->front() << sig.vcd_id << "\n";
            } else {
                os << "b" << *initial_values[i] << " " << sig.vcd_id << "\n";
            }
        }
        os << "$end\n";
    }

    std::string default_break_dump_path() const {
        std::ostringstream oss;
        oss << "break_" << cycle_count_ << ".vcd";
        return oss.str();
    }

    void dump_break_history(const std::string &outpath) {
        std::ofstream dump_ofs(outpath, std::ios::out | std::ios::trunc);
        if (!dump_ofs.is_open()) {
            throw std::runtime_error("Failed to open breakpoint dump VCD file: " + outpath);
        }
        write_header(dump_ofs, history_base_);
        std::string line;
        for (const auto &frame : history_) {
            if (frame.changes.empty()) continue;
            dump_ofs << "#" << (frame.cycle_index * cycle_time_) << "\n";
            for (const auto &[id, bits] : frame.changes) {
                line.clear();
                append_value_change(line, signals_[id], bits);
                dump_ofs << line;
            }
        }
        dump_ofs.flush();
        if (!dump_ofs) throw std::runtime_error("Failed to write breakpoint history: " + outpath);
    }

private:
    State state_ = State::Registering;
    std::vector<SignalInfo> signals_;
    std::ofstream ofs_;
    uint64_t cycle_time_ = 0;
    uint64_t write_interval_ = 0;
    uint64_t cycle_count_ = 0;
    uint64_t break_history_cycles_ = 64;
    bool breakpoint_mode_ = false;
    std::string buffer_;
    std::vector<uint32_t> changed_, previous_, active_;
    std::vector<std::optional<std::string>> history_base_;
    std::deque<CycleFrame> history_;
    std::vector<BreakPoint> break_points_;
};
