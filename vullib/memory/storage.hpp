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
#include <array>
#include <utility>

#include "../common.h"

#include <assert.h>

using std::array;

namespace vulstorage {

// A pending write needs one priority byte. Hold and reset supersede all
// ports, including writes issued later in the same tick.
template<typename T, uint32_t Ports>
class PendingWrite {
    static_assert(Ports >= 1 && Ports < 64);
    static constexpr uint8_t Idle = Ports, Hold = Ports + 1, Reset = Ports + 2;
    uint8_t state_ = Idle;
#ifndef NDEBUG
    uint64_t issued_ = 0;
#endif
    T value_{};

public:
    bool idle() const { return state_ == Idle; }

    template<uint32_t P>
    void write(const T &value) {
        static_assert(P < Ports);
        if (state_ > Idle) return;
#ifndef NDEBUG
        assert(!(issued_ & (uint64_t(1) << P)) &&
               "VulRegister::setnext() may only be called once per cycle for each write port");
        issued_ |= uint64_t(1) << P;
#endif
        if (Ports == 1 || P < state_) {
            value_ = value;
            state_ = P;
        }
    }
    void hold() { if (state_ != Reset) state_ = Hold; }
    void reset() { state_ = Reset; }
    void clear() {
        state_ = Idle;
#ifndef NDEBUG
        issued_ = 0;
#endif
    }
    void commit(T &data, const T &reset_value) {
        if (idle()) return;
        if (state_ < Idle) data = value_;
        else if (state_ == Reset) data = reset_value;
        clear();
    }
};

template<typename T, uint32_t WRPortNum>
class VulRegisterImpl {
    T data_{};
    PendingWrite<T, WRPortNum> pending_;
    T reset_value_{};

public:
    template<uint32_t P = 0>
    void setnext(const T &value) { pending_.template write<P>(value); }
    void holdnext() { pending_.hold(); }
    void resetnext() { pending_.reset(); }
    void apply_next_tick() { pending_.commit(data_, reset_value_); }
    const T& get() const { return data_; }
    operator const T&() const { return data_; }
    void _set_reset_value(const T &value) { reset_value_ = value; }
    void _reset() {
        data_ = reset_value_;
        pending_.clear();
    }
};

template<typename T>
using VulRegisterImpl1 = VulRegisterImpl<T, 1>;

template<typename T, uint32_t WRPortNum = 1>
class VulRegister : public VulRegisterImpl<T, WRPortNum> {};

template<typename T, uint32_t Size, uint32_t WRPortNum = 1>
class VulRegisterArrayFullImpl {

    static_assert(Size >= 1, "Size must be at least 1");
    static_assert(WRPortNum >= 1, "WRPortNum must be at least 1");
    static_assert(WRPortNum < 64, "WRPortNum must be less than 64");

protected:
    std::array<VulRegister<T, WRPortNum>, Size> data_;

public:
    template <uint32_t P = 0>
    void setnext(const uint32_t index, const T &value) {
        assert(index < Size);
        data_[index].template setnext<P>(value);
    }
    void holdnext(const uint32_t index) {
        assert(index < Size);
        data_[index].holdnext();
    }
    void holdnext() {
        for (auto &elem : data_) {
            elem.holdnext();
        }
    }
    void resetnext(const uint32_t index) {
        assert(index < Size);
        data_[index].resetnext();
    }
    void resetnext() {
        for (auto &elem : data_) {
            elem.resetnext();
        }
    }
    void apply_next_tick() {
        for (auto &elem : data_) {
            elem.apply_next_tick();
        }
    }
    const T& operator[](uint32_t index) const {
        assert(index < Size);
        return data_[index].get();
    }
    void _set_reset_value(const T &value) {
        for (auto &elem : data_) {
            elem._set_reset_value(value);
        }
    }
    void _set_reset_value(const array<T, Size> &values) {
        for (uint32_t i = 0; i < Size; i++) {
            data_[i]._set_reset_value(values[i]);
        }
    }
    void _reset() {
        for (auto &elem : data_) {
            elem._reset();
        }
    }
};

template<typename T, uint32_t Size, uint32_t WRPortNum = 1>
class VulRegisterArrayDirtyImpl {

    static_assert(Size >= 1, "Size must be at least 1");
    static_assert(WRPortNum >= 1, "WRPortNum must be at least 1");
    static_assert(WRPortNum < 64, "WRPortNum must be less than 64");

    std::array<T, Size> curr_{}, reset_values_{};
    std::array<PendingWrite<T, WRPortNum>, Size> pending_;
    std::array<uint32_t, Size> dirty_indices_{};
    uint32_t dirty_count_ = 0;

    auto &touch(uint32_t index) {
        assert(index < Size);
        auto &slot = pending_[index];
        if (slot.idle()) dirty_indices_[dirty_count_++] = index;
        return slot;
    }

public:
    VulRegisterArrayDirtyImpl() = default;
    VulRegisterArrayDirtyImpl(const T &value) { _set_reset_value(value); _reset(); }

    template<uint32_t P = 0>
    void setnext(uint32_t index, const T &value) {
        touch(index).template write<P>(value);
    }
    void apply_next_tick() {
        if (!dirty_count_) return;
        for (uint32_t i = 0; i < dirty_count_; ++i) {
            const auto index = dirty_indices_[i];
            pending_[index].commit(curr_[index], reset_values_[index]);
        }
        dirty_count_ = 0;
    }
    const T& operator[](uint32_t index) const {
        assert(index < Size);
        return curr_[index];
    }
    void holdnext(uint32_t index) { touch(index).hold(); }
    void resetnext(uint32_t index) { touch(index).reset(); }
    void holdnext() {
        for (uint32_t i = 0; i < Size; ++i) holdnext(i);
    }
    void resetnext() {
        for (uint32_t i = 0; i < Size; ++i) resetnext(i);
    }
    void _set_reset_value(const T &value) { reset_values_.fill(value); }
    void _set_reset_value(const array<T, Size> &values) { reset_values_ = values; }
    void _reset() {
        curr_ = reset_values_;
        for (uint32_t i = 0; i < dirty_count_; ++i) pending_[dirty_indices_[i]].clear();
        dirty_count_ = 0;
    }
};

template<typename T, uint32_t Size, uint32_t WRPortNum = 1>
class VulRegisterArray {

    static_assert(Size >= 1, "Size must be at least 1");
    static_assert(WRPortNum >= 1, "WRPortNum must be at least 1");
    static_assert(WRPortNum < 64, "WRPortNum must be less than 64");

    using ImplType = std::conditional_t<(Size <= 4 || (Size <= 16 && sizeof(T) <= 8)),
                                        VulRegisterArrayFullImpl<T, Size, WRPortNum>,
                                        VulRegisterArrayDirtyImpl<T, Size, WRPortNum>>;
    ImplType impl_;

public:
    VulRegisterArray() : impl_() {}
    VulRegisterArray(const T &initial_value) { _set_reset_value(initial_value); _reset(); }

    template <uint32_t P = 0>
    void setnext(const uint32_t index, const T &value) {
        impl_.template setnext<P>(index, value);
    }
    void holdnext(const uint32_t index) {
        impl_.holdnext(index);
    }
    void holdnext() {
        impl_.holdnext();
    }
    void resetnext(const uint32_t index) {
        impl_.resetnext(index);
    }
    void resetnext() {
        impl_.resetnext();
    }
    void apply_next_tick() {
        impl_.apply_next_tick();
    }
    const T& operator[](uint32_t index) const {
        return impl_[index];
    }
    void _set_reset_value(const T &value) {
        impl_._set_reset_value(value);
    }
    void _set_reset_value(const array<T, Size> &values) {
        impl_._set_reset_value(values);
    }
    void _reset() {
        impl_._reset();
    }
};

// Half-register views expose only the side owned by ordinary module logic.
template<class Storage> class PipelineWriteView {
    Storage &storage_;
public:
    explicit PipelineWriteView(Storage &storage) : storage_(storage) {}
    template<uint32_t P = 0, class... Args> void setnext(Args&&... args) {
        storage_.template setnext<P>(std::forward<Args>(args)...);
    }
};
template<class T, class Storage> class PipelineReadView {
    Storage &storage_;
public:
    explicit PipelineReadView(Storage &storage) : storage_(storage) {}
    const T& get() const { return storage_.get(); }
    operator const T&() const { return storage_.get(); }
    template<class U = T> auto operator[](uint32_t i) const -> decltype(std::declval<const U&>()[i]) { return storage_.get()[i]; }
};
template<class T, uint32_t Size, uint32_t Ports>
class PipelineReadView<T, VulRegisterArray<T, Size, Ports>> {
    VulRegisterArray<T, Size, Ports> &storage_;
public:
    explicit PipelineReadView(VulRegisterArray<T, Size, Ports> &storage) : storage_(storage) {}
    const T& operator[](uint32_t i) const { return storage_[i]; }
};

} // namespace vulstorage

using vulstorage::VulRegister;
using vulstorage::VulRegisterArray;
