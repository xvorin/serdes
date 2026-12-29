#pragma once

#include "serdes/3rd/nlohmann/json.hpp"
#include "serdes/types/extension/buffer.hpp"
#include "serdes/utils/base64.hpp"
#include "serdes/utils/utils.hpp"

#include "serdes/types/prototype.hpp"

#include <cerrno>
#include <istream>
#include <limits>
#include <iomanip>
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

        // 浮点: 最短可无损往返的十进制表示(grisu2 to_chars, 与 json dump 同源);
        // 整型走 std::to_string。标签分发把浮点分支的实例化限制在浮点类型,
        // 避免 nlohmann dtoa 的 static_assert 在整型/bool 上炸编译
        return to_string_impl(t, std::is_floating_point<T>());
    }

public:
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

        // 浮点: strtod 解析(与 to_string 的输出对齐, nan/inf/-inf 均可反读);
        // istringstream 的 num_get 在 libstdc++ 下不认这些字面量。
        // 严格度与整型路径一致: 前缀可解析但尾部残留(如 "1.5x")、溢出(ERANGE)均拒绝
        if (std::is_floating_point<T>::value) {
            errno = 0;
            char* end = nullptr;
            const double d = std::strtod(s.c_str(), &end);
            if (end == s.c_str() || *end != '\0' || errno == ERANGE) {
                throw InvalidValueException(s);
            }
            const T v = static_cast<T>(d);
            if (std::isfinite(d) && !std::isfinite(v)) {
                throw InvalidValueException(s); // float 溢出(1e40 -> inf)不可静默
            }
            return v;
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
    // 浮点: 有限值输出最短可无损往返的十进制表示(复用内置 nlohmann 的 grisu2 to_chars,
    // 与 json dump 完全同源, 无编译器/三方库差异)。std::to_string 是固定 6 位小数,
    // 25.0000001 会丢成 25.000000; ostream 默认 6 位有效数字同理。
    // grisu2 to_chars 仅支持有限值(assert), nan/inf 在此兜底为通用文本
    static std::string to_string_impl(T t, std::true_type /*浮点*/)
    {
        if (!std::isfinite(t)) {
            std::ostringstream oss;
            oss << std::setprecision(std::numeric_limits<T>::max_digits10) << t;
            return oss.str();
        }

        char buf[32];
        const auto end = ::nlohmann::detail::to_chars(buf, buf + sizeof(buf), t);
        return std::string(buf, end);
    }

    static std::string to_string_impl(T t, std::false_type /*整型*/)
    {
        return std::to_string(t);
    }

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

        // 空串回退默认值, 与 to_string 对未注册枚举值输出空串对称:
        // 否则 "默认/占位枚举值的实体 to_json 后无法 from_json 还原"(to/from 不对称)
        if (s.empty()) {
            return T();
        }

        throw InvalidValueException(s);
    }
};

}