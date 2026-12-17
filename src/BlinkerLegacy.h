#ifndef BLINKER_LEGACY_H
#define BLINKER_LEGACY_H

// This entry is for one legacy sketch. No dynamic schema and no V1 frames.
#ifndef BLINKER_LEGACY_FIELDS
#error "Generate a legacy field list first (tools/legacy_manifest.py)"
#endif
#ifndef BLINKER_LEGACY_REVISION
#define BLINKER_LEGACY_REVISION 1U
#endif
#include "BlinkerWiFi.h"
#include <Arduino.h>
#include <limits.h>
#include <math.h>
#include <string.h>
#include <type_traits>

#define BLINKER_CMD_ON "on"
#define BLINKER_CMD_OFF "off"
#define BLINKER_CMD_BUTTON_TAP "tap"
#define BLINKER_CMD_BUTTON_PRESSED "press"
#define BLINKER_CMD_BUTTON_RELEASED "pressup"

namespace blinker_legacy {
using blinker::ErrorCode;
using blinker::Result;
using blinker::StringView;
using blinker::EndpointHandle;
using blinker::EndpointValueView;

enum class Kind : uint8_t { Bool, Int, UInt, Real, Text, Button, Slider, Input };

inline StringView view(const char* s) {
    return StringView(s, s ? strlen(s) : 0);
}
inline blinker::FieldSpec field(StringView key, Kind kind) {
    using namespace blinker;
    if (kind == Kind::Input)
        return FieldSpec(key, EndpointKind::Action, ValueType::Text, AccessCommand);
    const bool writable = kind == Kind::Button || kind == Kind::Slider;
    const ValueType type =
        kind == Kind::Text ? ValueType::Text :
        kind == Kind::Real ? ValueType::Float64 :
        kind == Kind::UInt ? ValueType::UnsignedInteger :
        kind == Kind::Int || kind == Kind::Slider ? ValueType::SignedInteger :
        ValueType::Boolean;
    return FieldSpec(key, EndpointKind::Property, type,
                     AccessRead | AccessNotify | (writable ? AccessWrite : AccessNone));
}

typedef void (*TextHandler)(const String&);
typedef void (*SliderHandler)(int32_t);
struct Slot {
    Kind kind;
    TextHandler text;
    SliderHandler slider;
};

inline Result receive(void* context, const EndpointHandle&,
                      const EndpointValueView& value, const blinker::RxContext&) {
    Slot& slot = *static_cast<Slot*>(context);
    if (slot.kind == Kind::Slider && slot.slider) {
        int64_t n;
        Result result = value.asInt(n);
        if (!result) return result;
        if (n < INT32_MIN || n > INT32_MAX)
            return Result::failure(ErrorCode::ValueOutOfRange);
        slot.slider(static_cast<int32_t>(n));
    } else if (slot.kind == Kind::Button && slot.text) {
        bool b;
        Result result = value.asBool(b);
        if (!result) return result;
        slot.text(String(b ? BLINKER_CMD_ON : BLINKER_CMD_OFF));
    } else if (slot.kind == Kind::Input && slot.text) {
        StringView s;
        Result result = value.asText(s);
        if (!result) return result;
        String copy;
        for (size_t i = 0; i < s.size; ++i) {
            if (!s.data[i]) return Result::failure(ErrorCode::InvalidArgument);
            copy += s.data[i];
        }
        if (copy.length() != s.size) return Result::failure(ErrorCode::BufferTooSmall);
        slot.text(copy);
    } else {
        return Result::failure(ErrorCode::NotConfigured);
    }
    // A command is a request. Only a report by the sketch commits actual state.
    return Result::success();
}

#define BLINKER_LEGACY_COUNT(k,t) + 1
#define BLINKER_LEGACY_FIELD(k,t) field(k, Kind::t),
#define BLINKER_LEGACY_SLOT(k,t) { Kind::t, nullptr, nullptr },

class Adapter {
    static constexpr size_t count = 0 BLINKER_LEGACY_FIELDS(BLINKER_LEGACY_COUNT);
    const blinker::FieldSpec fields_[count];
    Slot slots_[count];
    blinker::Device device_;
    blinker::Product* product_;
    ErrorCode error_;
    bool active_;

    Adapter()
        : fields_{BLINKER_LEGACY_FIELDS(BLINKER_LEGACY_FIELD)},
          slots_{BLINKER_LEGACY_FIELDS(BLINKER_LEGACY_SLOT)},
          device_(fields_, blinker::DeviceConfig(BLINKER_LEGACY_REVISION)),
          product_(nullptr), error_(ErrorCode::Ok), active_(false) {}
    Adapter(const Adapter&) = delete;
    Adapter& operator=(const Adapter&) = delete;

    bool fail(ErrorCode code = ErrorCode::InvalidArgument) {
        error_ = code;
        return false;
    }
    bool finish(Result r) {
        error_ = r.code();
        return r.ok();
    }
    Slot* lookup(const char* key, bool forPrint = true) {
        if (forPrint && !active_) {
            fail(ErrorCode::NotConfigured);
            return nullptr;
        }
        if (key) {
            const size_t size = strlen(key);
            for (size_t i = 0; i < count; ++i)
                if (fields_[i].key.size == size && !memcmp(fields_[i].key.data, key, size))
                    return &slots_[i];
        }
        fail(ErrorCode::NotFound);
        return nullptr;
    }
    EndpointHandle endpoint(const char* key) {
        return device_.endpoints().find(view(key));
    }

public:
    static Adapter& instance() {
        static Adapter app;
        return app;
    }
    blinker::Device& device() { return device_; }
    ErrorCode lastError() const { return error_; }
    bool begin(const char* key, const char* ssid, const char* pass) {
        if (product_) return fail(ErrorCode::AlreadyExists);
        if (!key || !*key || !ssid || !*ssid || !pass) return fail();
        const blinker::WifiDeviceKeyProfile profile(view(key), view(ssid), view(pass));
        static blinker::Product session(device_, blinker::integration::lifecycle(profile));
        product_ = &session;
        if (!finish(session.begin())) return false;
        for (size_t i = 0; i < count; ++i) {
            Kind kind = slots_[i].kind;
            if (kind != Kind::Button && kind != Kind::Slider && kind != Kind::Input) continue;
            if (!finish(device_.endpoints().find(fields_[i].key).onCommand(receive, &slots_[i]))) {
                session.end();
                return false;
            }
        }
        active_ = true;
        return true;
    }
    void run() { if (active_) product_->run(); }
    bool connected() const { return active_ && product_->status().cloudReady; }

    bool attach(const char* key, Kind kind, TextHandler callback) {
        Slot* slot = lookup(key, false);
        if (!slot) return false;
        if (slot->kind != kind || !callback) return fail();
        slot->text = callback;
        return finish(Result::success());
    }
    bool attachSlider(const char* key, SliderHandler callback) {
        Slot* slot = lookup(key, false);
        if (!slot) return false;
        if (slot->kind != Kind::Slider || !callback) return fail();
        slot->slider = callback;
        return finish(Result::success());
    }
    bool attachData(TextHandler callback) { return attach("legacyInput", Kind::Input, callback); }
    bool unsupported() { return fail(ErrorCode::UnsupportedFeature); }
    bool vibrate() { return unsupported(); }

    bool print(const char* key, bool v) {
        Slot* s = lookup(key);
        if (!s) return false;
        if (s->kind != Kind::Bool && s->kind != Kind::Button) return fail();
        return finish(endpoint(key).set(v));
    }
    template<class T>
    typename std::enable_if<std::is_integral<T>::value &&
                            !std::is_same<T, bool>::value, bool>::type
    print(const char* key, T v) {
        Slot* s = lookup(key);
        if (!s) return false;
        const bool negative = std::is_signed<T>::value && v < 0;
        const int64_t lo = static_cast<int64_t>(v);
        const uint64_t hi = static_cast<uint64_t>(v);
        if (s->kind == Kind::Int || s->kind == Kind::Slider) {
            if (negative ? lo < INT32_MIN : hi > INT32_MAX)
                return fail(ErrorCode::ValueOutOfRange);
            return finish(endpoint(key).setInt(lo));
        }
        if (s->kind == Kind::UInt) {
            if (negative || hi > UINT32_MAX) return fail(ErrorCode::ValueOutOfRange);
            return finish(endpoint(key).setUnsigned(hi));
        }
        if (s->kind == Kind::Real) {
            if (negative ? lo < -9007199254740991LL : hi > 9007199254740991ULL)
                return fail(ErrorCode::ValueOutOfRange);
            return finish(endpoint(key).set(static_cast<double>(v)));
        }
        return fail();
    }
    bool print(const char* key, double v) {
        Slot* s = lookup(key);
        if (!s) return false;
        if (s->kind != Kind::Real) return fail();
        if (!isfinite(v)) return fail(ErrorCode::ValueOutOfRange);
        return finish(endpoint(key).set(v));
    }
    bool print(const char* key, const char* v) {
        Slot* s = lookup(key);
        if (!s) return false;
        if (!v) return fail();
        if (s->kind == Kind::Button) {
            if (!strcmp(v, BLINKER_CMD_ON)) return print(key, true);
            if (!strcmp(v, BLINKER_CMD_OFF)) return print(key, false);
        }
        if (s->kind != Kind::Text) return fail();
        return finish(endpoint(key).setText(view(v)));
    }
    bool print(const char* key, const String& v) {
        if (!v.c_str() || v.length() != strlen(v.c_str())) return fail();
        return print(key, v.c_str());
    }
    template<class K, class T>
    typename std::enable_if<std::is_same<K, String>::value, bool>::type
    print(const K& key, const T& v) {
        if (!key.c_str() || key.length() != strlen(key.c_str())) return fail();
        return print(key.c_str(), v);
    }
};

#undef BLINKER_LEGACY_COUNT
#undef BLINKER_LEGACY_FIELD
#undef BLINKER_LEGACY_SLOT

inline Adapter& app() { return Adapter::instance(); }

class Widget {
protected:
    String key_;
public:
    explicit Widget(const String& key) : key_(key) {}
    template<class T> bool print(const T& v) { return app().print(key_, v); }
    bool print() { return app().unsupported(); }
    template<class T> bool icon(const T&) { return app().unsupported(); }
    template<class T> bool color(const T&) { return app().unsupported(); }
    template<class T> bool unit(const T&) { return app().unsupported(); }
    template<class... T> bool text(const T&...) { return app().unsupported(); }
};

class Button : public Widget {
public:
    using Widget::Widget;
    bool attach(TextHandler cb) { return app().attach(key_.c_str(), Kind::Button, cb); }
};
class Slider : public Widget {
public:
    using Widget::Widget;
    bool attach(SliderHandler cb) { return app().attachSlider(key_.c_str(), cb); }
};
class Text : public Widget {
public:
    using Widget::Widget;
    template<class A> bool print(const A& a) { return app().print(key_, String(a)); }
    template<class A, class B> bool print(const A& a, const B& b) {
        String label(a), detail(b);
        const size_t size = label.length() + 1 + detail.length();
        label += '\n';
        label += detail.c_str();
        return label.length() == size && app().print(key_, label);
    }
};
inline Button& builtin() {
    static Button power("switch");
    return power;
}

class Logger {
    Print* out_ = nullptr;
    void write() { out_->println(); }
    template<class T, class... Args>
    void write(const T& t, const Args&... rest) {
        out_->print(t);
        write(rest...);
    }
public:
    void stream(Print& out) { out_ = &out; }
    void debugAll() {}
    template<class... Args> void log(const Args&... args) {
        if (out_) write(args...);
    }
};
inline Logger& logger() {
    static Logger dbg;
    return dbg;
}
} // namespace blinker_legacy

using BlinkerButton = blinker_legacy::Button;
using BlinkerNumber = blinker_legacy::Widget;
using BlinkerSlider = blinker_legacy::Slider;
using BlinkerText = blinker_legacy::Text;
#define BLINKER_LOG(...) (::blinker_legacy::logger().log(__VA_ARGS__))
#define BLINKER_DEBUG (::blinker_legacy::logger())
#define BUILTIN_SWITCH (::blinker_legacy::builtin())
#define Blinker (::blinker_legacy::app())
#endif
