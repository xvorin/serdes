#pragma once

#include "serdes/types/extension/buffer.hpp"
#include "serdes/utils/base64.hpp"
#include "serdes/utils/utils.hpp"

#include "serdes/types/prototype.hpp"

#include <istream>
#include <limits>
#include <sstream>
#include <string>
#include <type_traits>

namespace xvorin::serdes {

template <typename T, typename E = void>
struct Converter {
};

// arithmetic
template <typename T>
struct Converter<T, typename std::enable_if<std::is_arithmetic<T>::value>::type> {
    static std::string to_string(T t)
    {
        if (std::is_same<T, bool>::value) {
            return t ? "true" : "false";
        }

        return std::to_string(t);
    }

    static T from_string(const std::string& s)
    {
        if (std::is_same<T, bool>::value) {
            if (s == "true" || s == "True" || s == "1") {
                return true;
            }
            if (s == "false" || s == "False" || s == "0") {
                return false;
            }
            throw InvalidValueException(s);
        }

        check_limits<T>(s);

        std::istringstream ss(s);
        T v {};
        if (std::integral_constant<bool, sizeof(T) == 1>::value) {
            int v_int = 0;
            ss >> v_int;
            v = static_cast<T>(v_int);
        } else {
            ss >> v;
        }

        if (ss.fail() || !ss.eof()) {
            throw InvalidValueException(s);
        }
        return v;
    }

private:
    template <typename U>
    static void check_limits(const std::string& s)
    {
        std::istringstream ss(s);
        double v;
        ss >> v;
        if ((ss.fail() || !ss.eof())
            || v < std::numeric_limits<U>::lowest()
            || v > std::numeric_limits<U>::max()) {
            throw InvalidValueException(s);
        }
    }
};

// std::string
template <typename T>
struct Converter<T, typename std::enable_if<std::is_same<T, std::string>::value>::type> {
    static std::string to_string(T t)
    {
        return t;
    }

    static T from_string(const std::string& s)
    {
        return s;
    }
};

// buffer
template <typename T>
struct Converter<T, typename std::enable_if<std::is_same<T, buffer>::value>::type> {
    static std::string to_string(T t)
    {
        return (utils::is_ascii_string(t) || utils::is_utf8_string(t)) ? t : base64_encode(t);
    }

    static T from_string(const std::string& s)
    {
        // 仅当整串都是合法 base64(允许末尾 '=' 补位)时才解码, 否则按原串处理;
        // 旧实现遇到首个非 base64 字符即停, "plain text" 这类串会被部分解码成乱码
        if (is_pure_base64(s)) {
            return base64_decode(s);
        }
        return s;
    }

private:
    static bool is_pure_base64(const std::string& s)
    {
        if (s.empty() || 0 != s.size() % 4) {
            return false;
        }

        size_t padding = 0;
        for (size_t i = 0; i < s.size(); i++) {
            const auto c = s[i];
            if ('=' == c) {
                if (i + 2 < s.size()) { // '=' 只允许出现在末尾(最多两个)
                    return false;
                }
                padding++;
                continue;
            }
            const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || '+' == c || '/' == c;
            if (!ok) {
                return false;
            }
        }
        return padding <= 2 && padding < s.size(); // 至少 1 个有效字符, 补位至多 2 个
    }
};

// envar
template <typename T>
struct Converter<T, typename std::enable_if<std::is_same<T, envar>::value>::type> {
    static std::string to_string(T t)
    {
        return static_cast<std::string>(t);
    }

    static T from_string(const std::string& s)
    {
        return T(s);
    }
};

// enum
template <typename T>
struct Converter<T, typename std::enable_if<std::is_enum<T>::value>::type> {
    static std::string to_string(const T& t)
    {
        auto proto = std::static_pointer_cast<TraitedParameter<T>>(ParameterPrototype::query_prototype(typeid(T)));
        if (!proto) {
            return std::string();
        }

        auto iter = proto->enum_mapping.find(t);
        if (iter == proto->enum_mapping.end()) {
            return std::string();
        }

        return iter->second;
    }

    static T from_string(const std::string& s)
    {
        auto proto = std::static_pointer_cast<TraitedParameter<T>>(ParameterPrototype::query_prototype(typeid(T)));
        if (proto) {
            for (auto em : proto->enum_mapping) {
                if (em.second == s) {
                    return em.first;
                }
            }
        }

        throw InvalidValueException(s);
    }
};

}