#pragma once

#include "serdes/serdes/serdes.hpp"
#include "serdes/types/traits.hpp"
#include "serdes/validator/validator.hpp"

namespace xvorin::serdes {

template <typename T, typename E = void> //[T]ype & [E]nable
class StructSerdes : public Serdes {
};

// 变更通知作用域守卫: 序列化容器期间临时关闭 inform, 析构时恢复。
// 用 RAII 而非裸赋值, 序列化/回调抛异常时不会把全树的通知永久关死。
class InformDisabler {
public:
    explicit InformDisabler(std::shared_ptr<ParameterProfile> profile)
        : profile_(std::move(profile))
        , previous_(profile_->inform_enabled)
    {
        profile_->inform_enabled = false;
    }

    ~InformDisabler()
    {
        profile_->inform_enabled = previous_;
    }

    InformDisabler(const InformDisabler&) = delete;
    InformDisabler& operator=(const InformDisabler&) = delete;

private:
    std::shared_ptr<ParameterProfile> profile_;
    bool previous_;
};

// BASIC
template <typename T>
class StructSerdes<T, typename std::enable_if<is_basic<T>::value>::type> : public Serdes {
public:
    virtual void init(const Parameter& owner) override
    {
        validator.parse_verification_info(owner.attris.verinfo);
    }

private:
    virtual void serialize(std::shared_ptr<const Parameter> p, void* out) const override
    {
        auto parameter = std::static_pointer_cast<const TraitedParameter<T>>(p);
        auto& sout = *reinterpret_cast<T*>(out);

        if (!validator(parameter->value)) {
            parameter->profile()->violations[p->index()] = Converter<T>::to_string(parameter->value);
            return;
        }

        if (sout == parameter->value) {
            return;
        }

        if (!parameter->profile()->inform_enabled) {
            sout = parameter->value;
            return;
        }

        if (!parameter->attris.confirmer) {
            sout = parameter->value;
            parameter->inform_ancestor(parameter->index(), ParameterInformType::PIT_CHANGE,
                std::const_pointer_cast<Parameter>(p));
            return;
        }

        if (parameter->attris.confirmer(parameter->index(), &sout, &parameter->value)) {
            sout = parameter->value;
            parameter->inform_ancestor(parameter->index(), ParameterInformType::PIT_CHANGE,
                std::const_pointer_cast<Parameter>(p));
            return;
        }

        parameter->profile()->violations[p->index()] = Converter<T>::to_string(parameter->value);
    }

    virtual void deserialize(std::shared_ptr<Parameter> p, const void* in) override
    {
        auto parameter = std::static_pointer_cast<TraitedParameter<T>>(p);
        auto& sin = *reinterpret_cast<const T*>(in);

        parameter->value = sin;
    }

    Validator<T> validator;
};

// ENUM
template <typename T>
class StructSerdes<T, typename std::enable_if<is_enum<T>::value>::type> : public Serdes {
public:
    virtual void init(const Parameter& owner) override
    {
        validator.parse_verification_info(owner.attris.verinfo);
    }

private:
    virtual void serialize(std::shared_ptr<const Parameter> p, void* out) const override
    {
        auto parameter = std::static_pointer_cast<const TraitedParameter<T>>(p);
        auto& sout = *reinterpret_cast<T*>(out);

        if (!validator(parameter->value)) {
            parameter->profile()->violations[p->index()] = Converter<T>::to_string(parameter->value);
            return;
        }

        if (sout == parameter->value) {
            return;
        }

        if (!parameter->profile()->inform_enabled) {
            sout = parameter->value;
            return;
        }

        if (!parameter->attris.confirmer) {
            sout = parameter->value;
            parameter->inform_ancestor(parameter->index(), ParameterInformType::PIT_CHANGE,
                std::const_pointer_cast<Parameter>(p));
            return;
        }

        if (parameter->attris.confirmer(parameter->index(), &sout, &parameter->value)) {
            sout = parameter->value;
            parameter->inform_ancestor(parameter->index(), ParameterInformType::PIT_CHANGE,
                std::const_pointer_cast<Parameter>(p));
            return;
        }

        parameter->profile()->violations[p->index()] = Converter<T>::to_string(parameter->value);
    }

    virtual void deserialize(std::shared_ptr<Parameter> p, const void* in) override
    {
        auto parameter = std::static_pointer_cast<TraitedParameter<T>>(p);
        auto& sin = *reinterpret_cast<const T*>(in);

        parameter->value = sin;
    }

    Validator<T> validator;
};

// OBJECT
template <typename T>
class StructSerdes<T, typename std::enable_if<is_object<T>::value>::type> : public Serdes {
    virtual void serialize(std::shared_ptr<const Parameter> p, void* out) const override
    {
        auto parameter = std::static_pointer_cast<const TraitedParameter<T>>(p);

        for (const auto& child_pair : parameter->children()) {
            const auto& child = child_pair.second;
            auto schild = static_cast<char*>(out) + child->offset;
            child->serialize(schild);
        }
    }

    virtual void deserialize(std::shared_ptr<Parameter> p, const void* in) override
    {
        auto parameter = std::static_pointer_cast<TraitedParameter<T>>(p);

        for (auto& child_pair : (*parameter->mutable_children())) {
            auto& child = child_pair.second;
            auto schild = static_cast<const char*>(in) + child->offset;
            child->deserialize(schild);
        }
    }
};

// CONFIG_REF: 引用路径回写结构体, 加载后的内容与结构体内置缓存双向同步
template <typename T>
class StructSerdes<T, typename std::enable_if<is_subtree<T>::value>::type> : public Serdes {
    virtual void serialize(std::shared_ptr<const Parameter> p, void* out) const override
    {
        auto parameter = std::static_pointer_cast<const TraitedParameter<T>>(p);
        auto& sout = *reinterpret_cast<T*>(out);
        sout._subtree_sink_path_ = parameter->path;
        // 子参数偏移相对被引用配置类型(T::value_type)计算, 取该基类子对象
        auto& svalue = static_cast<typename T::value_type&>(sout);
        for (const auto& child_pair : parameter->children()) {
            const auto& child = child_pair.second;
            child->serialize(reinterpret_cast<char*>(&svalue) + child->offset);
        }
    }

    virtual void deserialize(std::shared_ptr<Parameter> p, const void* in) override
    {
        auto parameter = std::static_pointer_cast<TraitedParameter<T>>(p);
        auto& sin = *reinterpret_cast<const T*>(in);
        parameter->path = sin._subtree_sink_path_;
        // 子参数偏移相对被引用配置类型(T::value_type)计算, 取该基类子对象
        const auto& svalue = static_cast<const typename T::value_type&>(sin);
        for (auto& child_pair : (*parameter->mutable_children())) {
            auto& child = child_pair.second;
            child->deserialize(reinterpret_cast<const char*>(&svalue) + child->offset);
        }
    }
};

// SEQUENCE
template <typename T>
class StructSerdes<T, typename std::enable_if<is_sequence<T>::value>::type> : public Serdes {
    virtual void serialize(std::shared_ptr<const Parameter> p, void* out) const override
    {
        auto parameter = std::static_pointer_cast<const TraitedParameter<T>>(p);
        auto& sout = *reinterpret_cast<T*>(out);

        size_t counter = 0;
        for (auto& child : parameter->sorted_children()) {
            if (sout.size() <= counter) {
                sout.emplace_back();
                // 先通知再序列化: 回调里对节点的直接修改(path/字段)会被随后的序列化同步进结构体
                if (parameter->profile()->inform_enabled) {
                    const auto subkey = parameter->index() + "." + std::to_string(counter);
                    parameter->inform_ancestor(subkey, ParameterInformType::PIT_CREATE, child);
                }
                InformDisabler disabler(parameter->profile());
                child->serialize(&sout.back());
            } else {
                auto iter = sout.begin();
                for (size_t i = 0; i < counter; i++) {
                    iter++;
                }
                child->serialize(&(*iter));
            }
            counter++;
        }

        while (sout.size() > counter) {
            sout.pop_back();
            if (parameter->profile()->inform_enabled) {
                const auto subkey = parameter->index() + "." + std::to_string(sout.size());
                parameter->inform_ancestor(subkey, ParameterInformType::PIT_REMOVE, nullptr);
            }
        }
    }

    virtual void deserialize(std::shared_ptr<Parameter> p, const void* in) override
    {
        auto parameter = std::static_pointer_cast<TraitedParameter<T>>(p);
        auto& sin = *reinterpret_cast<const T*>(in);

        auto children = parameter->mutable_children();
        children->clear();

        size_t counter = 0;
        for (const auto& schild : sin) {
            const auto subkey = std::to_string(counter++);
            auto child = ParameterPrototype::create_parameter(parameter->detail, subkey, parameter);
            child->deserialize(&schild);
            children->emplace(subkey, child);
        }
    }
};

// MAP
template <typename T>
class StructSerdes<T, typename std::enable_if<is_map<T>::value>::type> : public Serdes {
    virtual void serialize(std::shared_ptr<const Parameter> p, void* out) const override
    {
        auto parameter = std::static_pointer_cast<const TraitedParameter<T>>(p);
        auto& sout = *reinterpret_cast<T*>(out);

        std::set<typename T::key_type> subkeys;
        for (const auto& child : parameter->children()) {
            auto subkey = Converter<typename T::key_type>::from_string(child.first);
            if (sout.find(subkey) == sout.end()) {
                // 先通知再序列化: 回调里对节点的直接修改(path/字段)会被随后的序列化同步进结构体
                if (parameter->profile()->inform_enabled) {
                    parameter->inform_ancestor(child.second->index(), ParameterInformType::PIT_CREATE, child.second);
                }
                InformDisabler disabler(parameter->profile());
                child.second->serialize(&sout[subkey]);
            } else {
                child.second->serialize(&sout[subkey]);
            }
            subkeys.insert(subkey);
        }

        for (auto iter = sout.begin(); iter != sout.end();) {
            if (subkeys.find(iter->first) == subkeys.end()) {
                const auto subkey = parameter->index() + "." + Converter<typename T::key_type>::to_string(iter->first);
                iter = sout.erase(iter);
                if (parameter->profile()->inform_enabled) {
                    parameter->inform_ancestor(subkey, ParameterInformType::PIT_REMOVE, nullptr);
                }
            } else {
                iter++;
            }
        }
    }

    virtual void deserialize(std::shared_ptr<Parameter> p, const void* in) override
    {
        auto parameter = std::static_pointer_cast<TraitedParameter<T>>(p);
        auto& sin = *reinterpret_cast<const T*>(in);

        auto children = parameter->mutable_children();
        children->clear();

        for (const auto& spair : sin) {
            const std::string subkey = Converter<typename T::key_type>::to_string(spair.first);
            auto child = ParameterPrototype::create_parameter(parameter->detail, subkey, parameter);
            child->deserialize(&spair.second);
            children->emplace(subkey, child);
        }
    }
};

// SET
template <typename T>
class StructSerdes<T, typename std::enable_if<is_set<T>::value>::type> : public Serdes {
    virtual void serialize(std::shared_ptr<const Parameter> p, void* out) const override
    {
        auto parameter = std::static_pointer_cast<const TraitedParameter<T>>(p);
        auto& sout = *reinterpret_cast<T*>(out);
        auto nout = T();

        for (auto& child : parameter->sorted_children()) {
            typename T::value_type schild;
            InformDisabler disabler(parameter->profile());
            child->serialize(&schild);
            nout.insert(schild);
        }

        // set 的增删由值集合比对得出, 无法回指元素节点(REMOVE 时节点已销毁, CREATE 未保留值->节点映射),
        // 且 child subkey 会整体重编号、没有稳定元素索引: node 一律为 nullptr, 索引为容器索引
        for (auto& v : sout) {
            if (nout.find(v) == nout.end() && parameter->profile()->inform_enabled) {
                parameter->inform_ancestor(parameter->index(), ParameterInformType::PIT_REMOVE, nullptr);
            }
        }

        for (auto& v : nout) {
            if (sout.find(v) == sout.end() && parameter->profile()->inform_enabled) {
                parameter->inform_ancestor(parameter->index(), ParameterInformType::PIT_CREATE, nullptr);
            }
        }

        sout.swap(nout);
    }

    virtual void deserialize(std::shared_ptr<Parameter> p, const void* in) override
    {
        auto parameter = std::static_pointer_cast<TraitedParameter<T>>(p);
        auto& sin = *reinterpret_cast<const T*>(in);

        auto children = parameter->mutable_children();
        children->clear();

        size_t counter = 0;
        for (const auto& schild : sin) {
            const std::string subkey = std::to_string(counter++);
            auto child = ParameterPrototype::create_parameter(parameter->detail, subkey, parameter);
            child->deserialize(&schild);
            children->emplace(subkey, child);
        }
    }
};

// PTR
template <typename T>
class StructSerdes<T, typename std::enable_if<is_smart_ptr<T>::value>::type> : public Serdes {
public:
private:
    virtual void serialize(std::shared_ptr<const Parameter> p, void* out) const override
    {
        auto parameter = std::static_pointer_cast<const TraitedParameter<T>>(p);
        auto& sout = *reinterpret_cast<T*>(out);

        if (!parameter->value && !sout) {
            return;
        }

        if (!parameter->value && sout) {
            sout = nullptr;
            return;
        }

        if (!sout) {
            sout = parameter->make_smart_ptr();
        }
        parameter->value->serialize(sout.get());
    }

    virtual void deserialize(std::shared_ptr<Parameter> p, const void* in) override
    {
        auto parameter = std::static_pointer_cast<TraitedParameter<T>>(p);
        auto& sin = *reinterpret_cast<const T*>(in);

        if (sin == nullptr) {
            parameter->value = nullptr;
            return;
        }

        if (parameter->value == nullptr) {
            parameter->value = ParameterPrototype::create_parameter(parameter->detail, "0", parameter);
        }

        parameter->value->deserialize(sin.get());
    }
};

}