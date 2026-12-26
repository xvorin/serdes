#pragma once

#include "serdes/serdes/format_type.hpp"
#include "serdes/utils/exception.hpp"

#include <algorithm>
#include <functional>
#include <list>
#include <memory>
#include <typeinfo>
#include <unordered_map>

#include <cxxabi.h>

namespace xvorin::serdes {

// 配置参数树整体行为
struct ParameterProfile {
    ParameterSerdesType serdes_type = ParameterSerdesType::PST_STRU; // 序列化行为
    bool inform_enabled = false; // 是否通知变更
    bool subtree_inline = false; // to_xxx 时 subtree 输出子树内容对象(true)还是路径字符串(false, 默认)
    bool subtree_sink = false; // 本次序列化是否顺带把 subtree 内容落盘(仅 save 打开; 由序列化闸门保护)
    // bool invalid = false; // 非法变更标记
    std::unordered_map<std::string, std::string> violations;
};

// 参数变更通知类型
enum class ParameterInformType {
    PIT_CREATE, // 参数添加
    PIT_REMOVE, // 参数删除
    PIT_CHANGE, // 参数变更
};

// 参数类型
enum class ParameterType {
    PT_BASIC,
    PT_ENUM,
    PT_OBJECT,
    PT_SEQUENCE, // vector or list
    PT_MAP, // map or unordered_map
    PT_SET, // set or unordered_set
    PT_PTR, // raw pointer & smart pointer
};

// 参数详细类型(对type_info的包装)
using ParameterDetailType = std::reference_wrapper<const std::type_info>;

struct ParameterDetailTypeHash {
    std::size_t operator()(ParameterDetailType code) const
    {
        return code.get().hash_code();
    }
};

struct ParameterDetailTypeEqual {
    bool operator()(ParameterDetailType lhs, ParameterDetailType rhs) const
    {
        return lhs.get() == rhs.get();
    }
};

class Parameter;

// 变更确认回调(basic/enum): (index, 旧值指针, 新值指针), 返回 false 拒绝本次变更
using ChangeConfirmer = std::function<bool(const std::string&, const void*, const void*)>;

// 变更通知回调(composite/ptr): (index, 事件类型, 关联节点), REMOVE 时 node 为 nullptr
using ChangeAnnouncer = std::function<void(const std::string&, ParameterInformType, const std::shared_ptr<Parameter>&)>;

// 参数注册期属性: 类型无关元信息 + 类型擦除的变更回调。
// 新增属性只需扩展本结构, clone/create_parameter/各节点构造签名均不必改动。
struct ParameterAttributes {
    std::string comment; // 参数注释
    std::string verinfo; // 校验信息

    ChangeConfirmer confirmer; // 变更前确认(basic/enum): 返回 false 拒绝本次变更
    ChangeAnnouncer announcer; // 变更后广播(composite/ptr): REMOVE 时 node 为 nullptr

    // 运行期对外序列化/反序列化开关(默认不跳过; 经 entity 的 enable_serialize/
    // enable_deserialize 切换; 仅作用于文本/pb 后端, PST_STRU 不受影响;
    // 运行期状态不参与 merge; 仅对象成员粒度可设置, 容器元素/指针内部节点会被重建而失效)
    bool skip_serialize = false;
    bool skip_deserialize = false;

    /// 合并 other 到自身(同名成员二次注册的场景), 规则:
    ///  - comment/verinfo: 取更长者(视为注册信息更完整)
    ///  - confirmer/announcer: 自身为空时继承 other
    /// 新增属性成员时, 合并规则只需在此处补充
    ParameterAttributes& merge(const ParameterAttributes& other)
    {
        if (other.comment.length() > comment.length()) {
            comment = other.comment;
        }
        if (other.verinfo.length() > verinfo.length()) {
            verinfo = other.verinfo;
        }
        if (!confirmer) {
            confirmer = other.confirmer;
        }
        if (!announcer) {
            announcer = other.announcer;
        }
        return *this;
    }
};

// 参数基类
class Parameter : public std::enable_shared_from_this<Parameter> {
public:
    Parameter(std::string subkey, ParameterType type, ParameterDetailType detail,
        size_t offset, ParameterAttributes attris)
        : subkey(std::move(subkey))
        , type(type)
        , detail(detail)
        , offset(offset)
        , attris(std::move(attris))
    {
    }

    virtual ~Parameter() = default;

    /**
     * 原型模式,获取已经注册的复杂参数结构
     * @param attris 属性来源节点(非空时 comment/verinfo/inform 取自它);
     *              用于 create_parameter 对 object/enum 成员按类型原型重建时,
     *              把注册成员上的属性在构造期传入(校验器/回调由此生效)
     */
    virtual std::shared_ptr<Parameter> clone(std::string newkey, size_t newoffset, const ParameterAttributes* attris = nullptr) const = 0;

    /**
     * 数据的序列化与反序列化
     * **序列化指从 内部数据结构 转换为 外部结构
     * **反序列化指从 外部结构 转换为 内部数据结构
     * **以上外部结构包括但不限于 C/C++对象、JSON、YAML、TOML、Protobuf 等
     */
    virtual void serialize(void* out) const = 0;
    virtual void deserialize(const void* in) = 0;

    /**
     * 只有基础类型需要实现此方法, 用于value的直接设置
     */
    virtual void from_string(const std::string& in)
    {
    }

    /**
     * 只有复合类型需要实现以下子节点相关接口
     */
    virtual void create_child(const std::string& newkey)
    {
        throw TypeNotSupport(index() + "." + newkey);
    }
    virtual void remove_child(const std::string& subkey)
    {
        throw TypeNotSupport(index() + "." + subkey);
    }

    virtual std::shared_ptr<Parameter> find_child(const std::string& subkey) const
    {
        return nullptr;
    }
    virtual const std::unordered_map<std::string, std::shared_ptr<Parameter>>& children() const
    {
        static const std::unordered_map<std::string, std::shared_ptr<Parameter>> empty_children;
        return empty_children;
    }
    virtual std::unordered_map<std::string, std::shared_ptr<Parameter>>* mutable_children()
    {
        return nullptr;
    }

    /**
     * 按顺序(默认 offset, 即成员声明顺序)取子节点; 复合节点可覆盖以使用自身策略
     */
    using SortCompareCallback = std::function<bool(std::shared_ptr<Parameter>, std::shared_ptr<Parameter>)>;
    virtual std::list<std::shared_ptr<Parameter>> sorted_children(SortCompareCallback cb = nullptr) const;

    /**
     * 参数变更通知: 由容器序列化同步时触发, 沿父链上抛。
     * @param node 事件关联节点; PIT_CREATE/PIT_CHANGE 传节点, PIT_REMOVE 时节点已移除传 nullptr。
     *             set 的增删事件不携带节点(由值集合比对产生, 无稳定元素节点/索引), 均传 nullptr, 索引为容器索引。
     *             回调在数据锁内执行, 只能直接读写节点, 禁止调用任何树 API
     */
    virtual void inform_ancestor(const std::string& index, ParameterInformType pit,
        const std::shared_ptr<Parameter>& node = nullptr) const
    {
    }

    std::string readable_type() const
    {
        return readable_type(type);
    }
    std::string readable_detail_type() const
    {
        return readable_detail_type(detail);
    }

    /**
     * 获取参数索引
     */
    std::string index() const
    {
        auto p = parent.lock();
        return p ? p->index() + "." + subkey : subkey;
    }

    /**
     * 获取参数树整体行为。
     * 注意: 返回的 profile 是树内共享状态, 其字段只能由库在锁内修改
     * (enable_inform/enable_subtree_inline 在数据锁内; save 在序列化闸门内设置 subtree_sink;
     * serdes_type 由序列化调用时写入)。外部请勿直接写, 否则与并发序列化形成数据竞争,
     * 且 subtree_sink 被外部置位会让普通 to_xxx 误写子树文件。
     */
    std::shared_ptr<ParameterProfile> profile() const
    {
        if (profile_) {
            return profile_;
        }

        auto p = parent.lock();
        if (p && p->profile()) {
            return profile_ = p->profile();
        }

        throw NeedRootProfile();
    }

    /**
     * 参数的调试信息
     */
    virtual std::string debug_self() const = 0;
    virtual std::string debug_releation(const std::string& prefix = "") const = 0;

    /**
     * 获取ParameterType可读字符串
     */
    static std::string readable_type(ParameterType type)
    {
        static const std::unordered_map<ParameterType, std::string> maptbl = {
            { ParameterType::PT_BASIC, "basic" },
            { ParameterType::PT_ENUM, "enum" },
            { ParameterType::PT_OBJECT, "object" },
            { ParameterType::PT_SEQUENCE, "sequence" },
            { ParameterType::PT_MAP, "map" },
            { ParameterType::PT_SET, "set" },
        };
        auto iter = maptbl.find(type);
        return iter == maptbl.end() ? "unknown" : iter->second;
    }

    /**
     * 获取ParameterDetailType可读字符串
     */
    static std::string readable_detail_type(const ParameterDetailType& type)
    {
        // __cxa_demangle 失败(非法名/分配失败)时返回 nullptr, 此时回退原始 mangled 名, 避免 std::string(nullptr) UB
        auto demangled_name = abi::__cxa_demangle(type.get().name(), 0, 0, 0);
        const auto raw = demangled_name ? std::string(demangled_name) : std::string(type.get().name());
        std::free(demangled_name);

        auto remove_angle_brackets = [](std::string raw, const std::string& key) -> std::string {
            auto begin = raw.find(key);
            while (begin != std::string::npos) {
                int symbol_count = 1;
                auto end = begin + key.length();
                for (; end < raw.size(); end++) {
                    if (raw[end] == '<') {
                        symbol_count++;
                    }
                    if (raw[end] == '>') {
                        symbol_count--;
                    }
                    if (0 == symbol_count) {
                        break;
                    }
                }
                raw = raw.substr(0, begin) + raw.substr(end + 1);
                begin = raw.find(key);
            }
            return raw;
        };

        auto remove_space = [](std::string raw) -> std::string {
            if (raw.find("<") == std::string::npos) {
                return raw;
            }
            raw.erase(std::remove_if(raw.begin(), raw.end(), ::isspace), raw.end());
            return raw;
        };

        auto replace = [](std::string raw, const std::string& src, const std::string& dst) -> std::string {
            auto begin = raw.find(src);
            while (begin != std::string::npos) {
                auto end = begin + src.length();
                raw = raw.substr(0, begin) + dst + raw.substr(end);
                begin = raw.find(src);
            }
            return raw;
        };

        auto pretty = remove_angle_brackets(raw, ", std::allocator<");
        pretty = remove_angle_brackets(pretty, ", std::less<");
        pretty = remove_angle_brackets(pretty, ", std::greater<");
        pretty = remove_angle_brackets(pretty, ", std::less_equal<");
        pretty = remove_angle_brackets(pretty, ", std::greater_equal<");
        pretty = remove_angle_brackets(pretty, ", std::hash<");
        pretty = remove_angle_brackets(pretty, ", std::equal_to<");
        pretty = remove_angle_brackets(pretty, ", std::default_delete<");
        pretty = remove_space(pretty);
        pretty = replace(pretty, "std::__cxx11::basic_string<char,std::char_traits<char>>", "std::string");
        pretty = replace(pretty, "__cxx11::", "");

        return pretty;
    }

private:
    template <typename T>
    friend class ParameterTree; // ONLY init_profile by ParameterTree

    void init_profile(ParameterSerdesType type = ParameterSerdesType::PST_STRU, bool enable = false)
    {
        auto p = parent.lock();
        if (p) {
            throw ProfileOnlyRoot(index());
        }

        if (!profile_) {
            profile_ = std::make_shared<ParameterProfile>();
        }

        profile_->serdes_type = type;
        profile_->inform_enabled = enable;
    }

public:
    const std::string subkey; // parameter index name
    const ParameterType type; // parameter type
    const ParameterDetailType detail; // parameter detail type (type_info)
    const size_t offset; // parameter offset in Parent Struct
    ParameterAttributes attris; // 注册期属性(RegisterRoot 会就地合并, 故非 const)

    std::weak_ptr<Parameter> parent;

    const ParameterAttributes& attributes() const
    {
        return attris;
    }

private:
    // reference to root, for tree scoped configuration
    mutable std::shared_ptr<ParameterProfile> profile_ = nullptr;
};

inline bool sort_parameter_by_offset(std::shared_ptr<Parameter> a, std::shared_ptr<Parameter> b)
{
    return a->offset < b->offset;
}

// 子节点按 offset(成员声明顺序)排序; 复合节点可覆盖以使用自身策略
inline std::list<std::shared_ptr<Parameter>> Parameter::sorted_children(SortCompareCallback cb) const
{
    std::list<std::shared_ptr<Parameter>> sorted;
    for (const auto& child_pair : children()) {
        sorted.push_back(child_pair.second);
    }

    sorted.sort(cb ? cb : sort_parameter_by_offset);
    return sorted;
}

inline bool sort_parameter_by_subkey(std::shared_ptr<Parameter> a, std::shared_ptr<Parameter> b)
{
    return a->subkey < b->subkey;
}

inline bool sort_parameter_by_number(std::shared_ptr<Parameter> a, std::shared_ptr<Parameter> b)
{
    return std::stoll(a->subkey) < std::stoll(b->subkey);
}

inline bool sort_parameter_by_suffix_number(std::shared_ptr<Parameter> a, std::shared_ptr<Parameter> b)
{
    std::string aprefix, bprefix;
    for (auto r = a->subkey.rbegin(); r != a->subkey.rend(); ++r) {
        if (std::isdigit(*r)) {
            aprefix.push_back(*r);
        } else {
            break;
        }
    }

    for (auto r = b->subkey.rbegin(); r != b->subkey.rend(); ++r) {
        if (std::isdigit(*r)) {
            bprefix.push_back(*r);
        } else {
            break;
        }
    }

    if (aprefix.empty() || bprefix.empty()) {
        return sort_parameter_by_subkey(a, b);
    }

    std::reverse(aprefix.begin(), aprefix.end());
    std::reverse(bprefix.begin(), bprefix.end());

    return std::stoll(aprefix) < std::stoll(bprefix);
}

// 类型萃取主模板
template <typename T, typename E = void>
struct TraitedParameter {
};

}