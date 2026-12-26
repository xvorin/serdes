#pragma once

#include "serdes/serdes/config.h"
#include "serdes/types/basic.hpp"
#include "serdes/types/basic_impl.hpp"
#include "serdes/types/composite_impl.hpp"
#include "serdes/types/enum.hpp"
#include "serdes/types/enum_impl.hpp"
#include "serdes/types/map.hpp"
#include "serdes/types/object.hpp"
#include "serdes/types/pointer.hpp"
#include "serdes/types/prototype.hpp"
#include "serdes/types/sequence.hpp"
#include "serdes/types/set.hpp"
#include "serdes/types/subtree_impl.hpp"

namespace xvorin::serdes {

// 注册回调装入属性: basic/enum = 确认回调(类型擦除打包); composite/ptr = 通知回调。
// cb 为空时不设置(保持空, 同名成员二次注册时由 merge 从 previous 继承)
template <typename R, typename E = void>
struct InformPacker;

template <typename R>
struct InformPacker<R, typename std::enable_if<is_basic<R>::value || is_enum<R>::value>::type> {
    static void pack(ParameterAttributes& attris, typename TraitedParameter<R>::informant cb)
    {
        if (!cb) {
            return;
        }
        attris.confirmer = [cb](const std::string& index, const void* oldv, const void* newv) {
            return cb(index, *static_cast<const R*>(oldv), *static_cast<const R*>(newv));
        };
    }
};

template <typename R>
struct InformPacker<R, typename std::enable_if<!is_basic<R>::value && !is_enum<R>::value>::type> {
    static void pack(ParameterAttributes& attris, typename TraitedParameter<R>::informant cb)
    {
        if (cb) {
            attris.announcer = std::move(cb);
        }
    }
};

class ParameterRegistrar {
public:
    template <typename P, typename M, typename E = void> //[P]arent & [M]ember
    struct RegisterParameter {
    };

    template <typename P, typename M> //[P]arent & [M]ember
    struct RegisterParameter<P, M, typename std::enable_if<is_composite<M>::value || is_smart_ptr<M>::value>::type> {
        RegisterParameter(std::string subkey, size_t offset, std::string comment = "",
            typename TraitedParameter<M>::informant cb = nullptr, std::string verinfo = "")
        {
            static_assert(is_support<P>::value && is_support<M>::value, "Do not support raw pointer, reference, const & volatile type");

            // 保存 父结构体类型 到类型模板容器中
            auto parent = SavePrototypeHelper<P>::save();
            // 保存 成员类型 到类型模板容器中
            SavePrototypeHelper<M>::save();

            // 存在同名成员, 合并成员属性
            auto previous = std::static_pointer_cast<TraitedParameter<M>>(parent->find_child(subkey));

            ParameterAttributes attris;
            attris.comment = std::move(comment);
            attris.verinfo = std::move(verinfo);
            attris.announcer = std::move(cb); // cb 为空时 announcer 亦为空, merge 会继承 previous
            if (previous) {
                attris.merge(previous->attris);
            }
            // 挂接成员类型: 记录偏移量 用于针对结构体的序列化与反序列化; 记录回调函数 用于变更通知
            auto child = std::make_shared<TraitedParameter<M>>(std::move(subkey), offset, std::move(attris));
            parent->insert_child(child);
        }
    };

    template <typename P, typename M> //[P]arent & [M]ember
    struct RegisterParameter<P, M, typename std::enable_if<!is_composite<M>::value && !is_smart_ptr<M>::value>::type> {
        RegisterParameter(std::string subkey, size_t offset, std::string comment = "",
            typename TraitedParameter<M>::informant cb = nullptr, std::string verinfo = "")
        {
            static_assert(is_support<P>::value && is_support<M>::value, "Do not support raw pointer, reference, const & volatile type");

            // 保存 父结构体类型 到类型模板容器中
            auto parent = SavePrototypeHelper<P>::save();
            // 保存 成员类型 到类型模板容器中
            SavePrototypeHelper<M>::save();

            // 存在同名成员, 合并成员属性
            auto previous = std::static_pointer_cast<TraitedParameter<M>>(parent->find_child(subkey));

            ParameterAttributes attris;
            attris.comment = std::move(comment);
            attris.verinfo = std::move(verinfo);
            InformPacker<M>::pack(attris, cb);
            if (previous) {
                attris.merge(previous->attris);
            }

            // 挂接成员类型: 记录偏移量 用于针对结构体的序列化与反序列化; 记录回调函数 用于变更通知
            auto child = std::make_shared<TraitedParameter<M>>(std::move(subkey), offset, std::move(attris));
            // 设置基础类型成员默认值
            P value {};
            child->value = *reinterpret_cast<M*>(reinterpret_cast<char*>(&value) + offset);
            parent->insert_child(child);
        }
    };

    template <typename P> //[P]arent
    struct HiddenParameter {
        explicit HiddenParameter(const std::string& subkey)
        {
            static_assert(is_support<P>::value, "Do not support raw pointer, reference, const & volatile type");

            // 保存 父结构体类型 到类型模板容器中
            auto parent = SavePrototypeHelper<P>::save();
            // 删除 成员
            if (nullptr == parent->mutable_children()) {
                return;
            }
            auto iter = parent->mutable_children()->find(subkey);
            if (iter != parent->mutable_children()->end()) {
                parent->mutable_children()->erase(iter);
            }
        }
    };

    template <typename R> //[R]oot
    struct RegisterRoot {
        RegisterRoot(size_t offset, const std::string& comment = "",
            typename TraitedParameter<R>::informant cb = nullptr, const std::string& verinfo = "")
        {
            static_assert(is_support<R>::value, "Do not support raw pointer, reference, const & volatile type");

            // 保存 结构体类型 到类型模板容器中
            auto root = SavePrototypeHelper<R>::save();

            // 挂接成员类型: 记录回调函数 用于变更通知
            if (!comment.empty()) {
                root->attris.comment = comment;
            }
            if (!verinfo.empty()) {
                root->attris.verinfo = verinfo;
            }
            if (cb) {
                InformPacker<R>::pack(root->attris, std::move(cb));
            }
        }
    };

    template <typename E> //[E]num
    struct RegisterEnum {
        RegisterEnum(E key, const std::string& value)
        {
            static_assert(is_enum<E>::value, "Not a enum type!");
            // 保存 结构体类型 到类型模板容器中
            auto root = SavePrototypeHelper<E>::save();
            root->enum_mapping[key] = value;
        }
    };

    template <typename B, typename D> //[B]ase & [D]rive
    struct RegisterInheritRelation {
        RegisterInheritRelation()
        {
            static_assert(is_support<B>::value && is_support<D>::value, "Do not support pointer, reference or const type!");
            static_assert(is_object<B>::value && is_object<D>::value, "Must be struct or class!");
            static_assert(std::is_base_of<B, D>::value, "Has no inheritance relationship!");

            // 保存继承关系
            SavePrototypeHelper<B>::save();
            auto drive = SavePrototypeHelper<D>::save();
            drive->bases.insert(typeid(B));
        }
    };

private:
    template <typename T, typename E = void>
    struct SavePrototypeHelper {
    };

    template <typename T>
    struct SavePrototypeHelper<T, typename std::enable_if<!is_stl<T>::value>::type> {
        using W = TraitedParameter<T>; // [W]rapper
        static std::shared_ptr<W> save()
        {
            auto proto = ParameterPrototype::query_prototype(typeid(T));
            if (!proto) {
                proto = std::make_shared<W>("prototype", 0, ParameterAttributes());
                ParameterPrototype::insert_prototype(typeid(T), proto);
            }
            return std::static_pointer_cast<W>(proto);
        }
    };

    template <typename T>
    struct SavePrototypeHelper<T, typename std::enable_if<is_stl<T>::value>::type> {
        using W = TraitedParameter<T>; // [W]rapper
        static std::shared_ptr<W> save()
        {
            SavePrototypeHelper<typename W::subtype>::save(); // 递归保存子类型

            auto proto = ParameterPrototype::query_prototype(typeid(T));
            if (!proto) {
                proto = std::make_shared<W>("prototype", 0, ParameterAttributes());
                ParameterPrototype::insert_prototype(typeid(T), proto);
            }
            return std::static_pointer_cast<W>(proto);
        }
    };
};

}

#define PARAMETER_HELPER_NAME(n) PARAMETER_HELPER_NAME_LEVEL1(n)
#define PARAMETER_HELPER_NAME_LEVEL1(n) PARAMETER_HELPER_NAME_LEVEL2(n)
#define PARAMETER_HELPER_NAME_LEVEL2(n) ParameterRegister##n

#define DEFINE_PARAM(P, m, ...)                                                     \
    static xvorin::serdes::ParameterRegistrar::RegisterParameter<P, decltype(P::m)> \
        PARAMETER_HELPER_NAME(__COUNTER__) { #m, (size_t)(&((P*)0)->m), ##__VA_ARGS__ };

#define HIDDEN_PARAM(P, m)                                        \
    static xvorin::serdes::ParameterRegistrar::HiddenParameter<P> \
        PARAMETER_HELPER_NAME(__COUNTER__) { #m };

#define DEFINE_ROOT(R, ...)                                    \
    static xvorin::serdes::ParameterRegistrar::RegisterRoot<R> \
        PARAMETER_HELPER_NAME(__COUNTER__) { 0, ##__VA_ARGS__ };

#define DEFINE_INHERIT(B, D)                                                 \
    static xvorin::serdes::ParameterRegistrar::RegisterInheritRelation<B, D> \
        PARAMETER_HELPER_NAME(__COUNTER__);

#define DEFINE_ENUM(E, m)                                      \
    static xvorin::serdes::ParameterRegistrar::RegisterEnum<E> \
        PARAMETER_HELPER_NAME(__COUNTER__) { E::m, #m };
