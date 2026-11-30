#pragma once
#include <atomic>

namespace fc2vr {
// Config remains copyable during startup; runtime preferences may be read by
// animation workers as well as their game-thread owner.
template<class T> struct LiveValue {
    std::atomic<T> value;
    LiveValue(T v=T{}):value(v){}
    LiveValue(const LiveValue& v):value(v.value.load()){}
    LiveValue& operator=(const LiveValue& v) {value.store(v.value.load());return *this;}
    LiveValue& operator=(T v) {value.store(v);return *this;}
    operator T() const {return value.load();}
};
}
