#pragma once

#include "serdes/types/parameter.hpp"
#include <unordered_map>

namespace xvorin::serdes {

// ============================================================================
// 原型体系的两层结构与属性传递(理解 create_parameter 的前提):
//
// 注册期形成两棵互不相同的"类型原型"树:
//   父类型原型:  children = 成员槽位(携带 DEFINE_PARAM 的 comment/verinfo/confirmer)
//   成员类型原型: children = 嵌套成员的槽位 / enum_mapping; 槽位属性恒为空
//   (属性是 [父,成员槽位] 维度的——同一类型可作多个父的成员且属性各异, 故不能挂在类型上)
//
// 建树期对 OBJECT/ENUM 成员不能直接 clone 成员槽位, 必须按"成员类型的原型"重建, 原因:
//   1. object: 成员槽位节点没有 children(嵌套成员注册在成员类型的原型上),
//      直接 clone 出来是空壳, 必须到成员类型的原型嫁接完整子树;
//   2. enum: 槽位上的 enum_mapping 是注册时刻的快照, DEFINE_ENUM 可能在其他 TU
//      稍后注册(静态初始化顺序不保证), 按类型原型重建才能拿到运行期完整映射。
//
// 而成员类型的原型槽位属性恒为空, 因此重建时必须把成员槽位的属性经 attris
// 参数在构造期传入——否则 comment/verinfo 丢失、confirmer 不生效(校验器/回调
// 在构造时初始化)。回归用例: test_enum_verinfo / test_member_inform。
//
// 其余 clone 场景(根节点/容器元素/指针内部节点/subtree 与基类成员嫁接)属性与
// 节点同源, attris 保持 nullptr 即可。
// ============================================================================
struct ParameterPrototype {
public:
    static std::shared_ptr<Parameter> create_parameter(const ParameterDetailType& type)
    {
        return create_parameter(type, "need_children_under_this", nullptr, 0);
    }

    static std::shared_ptr<Parameter> create_parameter(const ParameterDetailType& type, const std::string& newkey,
        std::shared_ptr<Parameter> parent)
    {
        return create_parameter(type, newkey, parent, 0);
    }

    static std::shared_ptr<Parameter> create_parameter(const ParameterDetailType& type, const std::string& newkey,
        std::shared_ptr<Parameter> parent, size_t offset, const ParameterAttributes* attris = nullptr)
    {
        auto proto = ParameterPrototype::query_prototype(type);
        if (!proto) {
            throw PrototypeNotFound(Parameter::readable_detail_type(type) + " for " + newkey);
        }

        std::shared_ptr<Parameter> created = proto->clone(newkey, offset, attris);
        created->parent = parent;

        if (created->type != ParameterType::PT_OBJECT) {
            return created;
        }

        auto children = created->mutable_children();

        for (auto& child_pair : (*children)) {
            auto& ochild = child_pair.second;
            if (ochild->type != ParameterType::PT_OBJECT && ochild->type != ParameterType::PT_ENUM) {
                continue;
            }

            // object/enum 成员按类型原型重建(enum 映射取运行期完整快照),
            // 注册成员 ochild 的属性在构造期传入(校验器/回调由此生效)
            auto nchild = ParameterPrototype::create_parameter(ochild->detail, ochild->subkey, created, ochild->offset, &ochild->attributes());
            ochild.swap(nchild);
        }

        return created;
    }

    static std::string debug_string()
    {
        bool first_item = true;
        std::stringstream ss;
        for (auto& temp : container()) {
            ss << (first_item ? (first_item = !first_item, "") : "\n");
            ss << "PROTOTYPE:"
               << Parameter::readable_detail_type(temp.first)
               << std::endl
               << temp.second->debug_releation("    ");
        }
        return ss.str();
    }

private:
    using PrototypeContainer = std::unordered_map<ParameterDetailType, std::shared_ptr<Parameter>,
        ParameterDetailTypeHash, ParameterDetailTypeEqual>;

    static PrototypeContainer& container()
    {
        static PrototypeContainer prototypes;
        return prototypes;
    }

    static std::shared_ptr<Parameter> query_prototype(const ParameterDetailType& type)
    {
        const auto& prototypes = container();
        auto iter = prototypes.find(type);
        return (iter == prototypes.end()) ? nullptr : iter->second;
    }

    static void insert_prototype(const ParameterDetailType& type, std::shared_ptr<Parameter> proto)
    {
        auto& prototypes = container();
        auto iter = prototypes.find(type);

        if (iter != prototypes.end()) {
            throw PrototypeDuplicate(Parameter::readable_detail_type(type));
        }
        prototypes[type] = proto;
    }

    friend class ParameterRegistrar;

    template <typename T, typename E>
    friend class Converter;
};
}