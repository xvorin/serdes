#include "definitions.hpp"
#include "util.hpp"

#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace xvorin::serdes;

// 补充覆盖: 字符串数值解析/单字节整型/buffer 明文/toml null/注释(含多行)/DEFINE_ROOT/HIDDEN_PARAM/
// create(defval)/指针 create-remove/容器增删与 set/unordered 往返/枚举校验/命令行(ignore_foreign 与值内'=')/
// 未知 key 忽略/字符串转义/XML 特殊 key/类型不匹配与不存在子项

// ---- 本 TU 专用注册结构 ----

// 多行注释 + root 注释 + 隐藏成员
struct TCommentRoot {
    int a = 1;
    int b = 2;
};
DEFINE_ROOT(TCommentRoot, "根注释")
DEFINE_PARAM(TCommentRoot, a, "第一行\n第二行")
DEFINE_PARAM(TCommentRoot, b, "b注释")
HIDDEN_PARAM(TCommentRoot, b)

// 枚举校验: verinfo 限定取值 0/2(回归: create_parameter 按类型原型重建时 verinfo 曾在校验器初始化后才合并)
struct TEnumValid {
    TColor c = TColor::RED;
};
DEFINE_PARAM(TEnumValid, c, "c", nullptr, "0,2")

// XML 特殊 key 的 map(数字开头/中文, 非法标签名 -> param + name 属性)
struct TXmlKeyRoot {
    std::map<std::string, int> m;
};
DEFINE_PARAM(TXmlKeyRoot, m, "m")

// 1 字节整型 + 字符串
struct TByteRoot {
    int8_t i8 = -1;
    uint8_t ui8 = 1;
    std::string s = "Hi";
};
DEFINE_PARAM(TByteRoot, i8, "i8")
DEFINE_PARAM(TByteRoot, ui8, "ui8")
DEFINE_PARAM(TByteRoot, s, "s")

// object/enum 成员上的 inform 回调(回归: create_parameter 按类型原型重建时曾把回调丢弃)
static std::vector<std::string> g_member_events;
static void on_leaf_inform(const std::string& index, ParameterInformType pit, const std::shared_ptr<Parameter>&)
{
    const char* name = (pit == ParameterInformType::PIT_CREATE) ? "create"
        : (pit == ParameterInformType::PIT_REMOVE)              ? "remove"
                                                                : "change";
    g_member_events.push_back(std::string(name) + ":" + index);
}
static bool on_color_inform(const std::string& index, TColor, TColor)
{
    g_member_events.push_back("cb:" + index);
    return true;
}

struct TMemberInformRoot {
    TLeaf leaf;
    TColor color = TColor::RED;
};
DEFINE_PARAM(TMemberInformRoot, leaf, "leaf", on_leaf_inform)
DEFINE_PARAM(TMemberInformRoot, color, "color", on_color_inform)

// ---- 字符串 -> 数值解析(修复回归: 单字节整型按字符解析 / 尾部垃圾静默截断) ----

static void test_numeric_string_parsing()
{
    auto ep = create<TByteRoot>("t");
    ep->set("t.ui8", "5");
    CHECK(ep->get<uint8_t>("t.ui8") == 5); // 修复前得 53('5' 字符)
    ep->set("t.i8", "-1");
    CHECK(ep->get<int8_t>("t.i8") == -1); // 修复前得 45('-' 字符)
    ep->set("t.ui8", "255");
    CHECK(ep->get<uint8_t>("t.ui8") == 255);
    ep->set("t.i8", "-128");
    CHECK(ep->get<int8_t>("t.i8") == -128);

    // 越界 -> InvalidValueException(不再静默截断)
    CHECK_THROW(ep->set("t.ui8", "300"), InvalidValueException);
    CHECK_THROW(ep->set("t.i8", "300"), InvalidValueException);
    CHECK_THROW(ep->set("t.i8", "-300"), InvalidValueException);

    // 严格解析: 没消费到串尾(尾部残留/尾部空格)一律拒绝; 前导空白由流提取自动跳过
    auto ep2 = create<TFileRoot>("t2");
    CHECK_THROW(ep2->set("t2.i", "12abc"), InvalidValueException);
    CHECK_THROW(ep2->set("t2.i", " 12 "), InvalidValueException);
    CHECK_THROW(ep2->set("t2.i", "1 2"), InvalidValueException);
    CHECK_THROW(ep2->set("t2.i", "1.5x"), InvalidValueException);
    CHECK_THROW(ep2->set("t2.i", ""), InvalidValueException);
    CHECK_THROW(ep2->set("t2.i", "abc"), InvalidValueException);
    ep2->set("t2.i", " 12");
    CHECK(ep2->get<int>("t2.i") == 12);

    // 负浮点(回归: 曾被 numeric_limits::min() 当作最小正数而全杀)
    auto ep3 = create<TBasic>("t3n");
    ep3->set("t3n.d", "-2.5");
    CHECK(ep3->get<double>("t3n.d") == -2.5);
    ep3->set("t3n.f", "-0.5");
    CHECK(ep3->get<float>("t3n.f") == -0.5f);

    // 64 位边界(TBasic 的 i64/ui64)
    auto ep64 = create<TBasic>("t64");
    ep64->set("t64.i64", "-9223372036854775808");
    CHECK(ep64->get<int64_t>("t64.i64") == -9223372036854775807LL - 1);
    ep64->set("t64.i64", "9223372036854775807");
    CHECK(ep64->get<int64_t>("t64.i64") == 9223372036854775807LL);
    ep64->set("t64.ui64", "18446744073709551615");
    CHECK(ep64->get<uint64_t>("t64.ui64") == 18446744073709551615ULL);
}

// ---- buffer 明文往返(修复回归: 部分解码缺陷) ----

static void test_buffer_plain_text()
{
    auto ep = create<TBasic>("t");
    ep->set("t.buf", "plain text");
    CHECK(ep->get<buffer>("t.buf") == std::string("plain text")); // 修复前被部分解码成乱码

    // 序列化仍编码为 base64, 读回还原
    const std::string j = ep->to_json();
    CHECK_STR_CONTAINS(j, base64_encode("plain text"));
    auto ep2 = create<TBasic>("t2");
    ep2->from_json(j);
    CHECK(ep2->get<buffer>("t2.buf") == std::string("plain text"));

    // 纯 base64 串(整串合法)照常解码
    ep->set("t.buf", std::string("\x00\x01\x02\xFE\xFF", 5));
    const std::string b64 = base64_encode(ep->get<buffer>("t.buf"));
    ep->set("t.buf", b64);
    const auto back = ep->get<buffer>("t.buf");
    CHECK(back.size() == 5 && 0 == std::memcmp(back.data(), "\x00\x01\x02\xFE\xFF", 5));
}

// ---- toml null(解析侧允许, 读取侧应与 json/yaml 一致: 保持当前值) ----

static void test_toml_null()
{
    auto ep = create<TBasic>("t");
    ep->from_toml("i8 = null\ni32 = 7\ns = null\nb = null\nbuf = null\nenv = null");
    CHECK(ep->get<int8_t>("t.i8") == -1); // null -> 保持默认
    CHECK(ep->get<int32_t>("t.i32") == 7);
    CHECK(ep->get<std::string>("t.s") == "Hi");
    CHECK(ep->get<bool>("t.b") == true);
    CHECK(ep->get<buffer>("t.buf") == std::string("\0\1\2\3", 4));
    CHECK(ep->value().env.original() == "${HOME}/sth");

    // toml null 是合法输入语义(读侧不崩, 与 json/yaml 一致: 保持当前值)
    auto ep2 = create<TFileRoot>("t2");
    ep2->from_toml("v = null");
    CHECK(ep2->value().v.size() == 2); // 序列容器整体为 null -> 不动(仍为默认 {1,2})
}

// ---- 注释输出: toml 多行注释逐行 '#', xml 注释节点 ----

static void test_comments_output()
{
    auto ep = create<TCommentRoot>("c");
    const std::string toml = ep->to_toml();
    CHECK_STR_CONTAINS(toml, "#根注释");
    CHECK_STR_CONTAINS(toml, "#第一行");
    CHECK_STR_CONTAINS(toml, "#第二行");

    const std::string xml = ep->to_xml();
    CHECK_STR_CONTAINS(xml, "<!--根注释-->");
    CHECK_STR_CONTAINS(xml, "<!--第一行\n第二行-->");

    // 多行注释往返: 读回不破坏
    auto ep2 = create<TCommentRoot>("c2");
    ep2->from_toml(toml);
    CHECK(ep2->get<int>("c2.a") == 1);
}

// ---- DEFINE_ROOT 注释 / HIDDEN_PARAM 隐藏成员 ----

static void test_root_comment_and_hidden_param()
{
    // HIDDEN_PARAM 已把 b 从原型移除: 结构与输出中都不应出现
    auto ep = create<TCommentRoot>("c");
    CHECK(nullptr == ep->exist("c.b"));
    CHECK_STR_CONTAINS(ep->to_json(), "\"a\"");
    CHECK(ep->to_json().find("\"b\"") == std::string::npos);
}

// ---- create(root, defval) ----

static void test_create_with_defval()
{
    TFileRoot def;
    def.i = 99;
    def.s = "defval";
    def.v = { 7, 8 };

    auto ep = create<TFileRoot>("r", def);
    CHECK(ep->get<int>("r.i") == 99);
    CHECK(ep->get<std::string>("r.s") == "defval");
    CHECK(ep->get<int>("r.v.1") == 8);
    CHECK(ep->value().i == 99); // value_ 缓存同步

    // 默认值违反 verinfo -> 构造即抛
    TValidated bad;
    bad.level = 10;
    CHECK_THROW({ auto ep2 = create<TValidated>("tv", bad); }, ViolationException);
}

// ---- 指针成员 create/remove ----

static void test_ptr_create_remove()
{
    auto ep = create<TPtr>("p");
    // 空指针: create 挂入元素
    ep->create("p.nullsp.0");
    ep->set("p.nullsp.0.x", "9");
    CHECK(ep->get<int>("p.nullsp.0.x") == 9);

    // 非空指针再 create -> IndexDuplicate
    CHECK_THROW(ep->create("p.nullsp.0"), IndexDuplicate);
    CHECK_THROW(ep->create("p.sp.0"), IndexDuplicate);

    // remove 元素 -> 指针回空
    ep->remove("p.nullsp.0");
    CHECK(ep->debug_string().find("nullsp = nullptr") != std::string::npos);
    CHECK(nullptr == ep->exist("p.nullsp.0"));

    // 非法 subkey -> ParameterNotFound
    CHECK_THROW(ep->remove("p.sp.1"), ParameterNotFound);
}

// ---- 容器增删(编号重排)与 set/unordered 往返 ----

static void test_container_edit_and_roundtrip()
{
    auto ep = create<TStl>("s");
    // vector 删除后重新编号
    ep->remove("s.vi.0");
    CHECK(ep->get<int>("s.vi.0") == 2);
    CHECK(ep->get<int>("s.vi.1") == 3);
    // list 尾部追加 + 删除
    ep->create("s.ls.2");
    ep->set("s.ls.2", "c");
    CHECK(ep->get<std::string>("s.ls.2") == "c");
    ep->remove("s.ls.0");
    CHECK(ep->get<std::string>("s.ls.0") == "b");
    CHECK(ep->get<std::string>("s.ls.1") == "c");

    // set/unordered_set/unordered_map 往返(json/toml)
    const std::string j = ep->to_json();
    auto ep2 = create<TStl>("s2");
    ep2->from_json(j);
    CHECK(ep2->value().si == std::set<int>({ 5, 6 }));
    CHECK(ep2->value().uss.size() == 2);
    CHECK(ep2->value().uss.count("x") == 1 && ep2->value().uss.count("y") == 1);
    CHECK(ep2->value().umis.at(1) == "u1" && ep2->value().umis.at(2) == "u2");

    auto ep3 = create<TStl>("s3");
    ep3->from_toml(ep->to_toml());
    CHECK(ep3->value().si == std::set<int>({ 5, 6 }));
    CHECK(ep3->value().uss.size() == 2);
    // yaml/xml 同
    auto ep4 = create<TStl>("s4");
    ep4->from_yaml(ep->to_yaml());
    CHECK(ep4->value().si == std::set<int>({ 5, 6 }));
    auto ep5 = create<TStl>("s5");
    ep5->from_xml(ep->to_xml());
    CHECK(ep5->value().uss.size() == 2);
}

// ---- 枚举 verinfo 校验(回归: 曾因 verinfo 构造后才合并而整体失效) ----

static void test_enum_verinfo()
{
    auto ep = create<TEnumValid>("e");
    ep->set("e.c", "RED");
    CHECK(ep->get<TColor>("e.c") == TColor::RED);
    ep->set("e.c", "BLUE"); // 2 在 {0,2} 内
    CHECK(ep->get<TColor>("e.c") == TColor::BLUE);
    CHECK_THROW(ep->set("e.c", "GREEN"), ViolationException); // 1 不在 {0,2} 内
}

// ---- object/enum 成员的 inform 回调(回归: 曾被 create_parameter 静默丢弃) ----

static void test_member_inform()
{
    g_member_events.clear();
    auto ep = create<TMemberInformRoot>("m");
    ep->enable_inform(true);

    ep->set("m.leaf.x", "5");
    bool leaf_event = false;
    for (const auto& e : g_member_events) {
        if (e == "change:m.leaf.x") {
            leaf_event = true;
        }
    }
    CHECK(leaf_event); // object 成员回调迁回后应收到子成员变更事件

    ep->set("m.color", "GREEN");
    bool color_cb = false;
    for (const auto& e : g_member_events) {
        if (e == "cb:m.color") {
            color_cb = true;
        }
    }
    CHECK(color_cb); // enum 成员回调迁回后应被调用
}

// ---- 命令行: ignore_foreign / 值内含 '=' ----

static void test_command_line_foreign_and_eq()
{
    auto ep = create<TFileRoot>("r");
    char a0[] = "prog";
    char a1[] = "--r.i=1";
    char a2[] = "--other.i=2";
    char a3[] = "--create";
    char a4[] = "other.v.0";
    char* argv[] = { a0, a1, a2, a3, a4 };
    // 共享命令行, 只认领自身参数: foreign 的 set/create 被丢弃, 不抛异常
    ep->parse_command_line(5, argv, true);
    CHECK(ep->get<int>("r.i") == 1);

    // 不忽略 foreign -> 对方组件的参数触发 ParameterNotFound
    CHECK_THROW(ep->parse_command_line(5, argv), ParameterNotFound);

    // 值内含 '=': 只按首个 '=' 切开
    char b0[] = "prog";
    char b1[] = "--r.s=a=b";
    char* argv2[] = { b0, b1 };
    ep->parse_command_line(2, argv2);
    CHECK(ep->get<std::string>("r.s") == "a=b");
}

// ---- 未知 key 忽略 / 类型不匹配 / 不存在子项 ----

static void test_unknown_and_type_mismatch()
{
    auto ep = create<TFileRoot>("r");
    // 未注册 key 被忽略, 已注册 key 正常
    ep->from_json(R"({"i":5,"unknown":1})");
    CHECK(ep->get<int>("r.i") == 5);

    // get 类型不匹配 -> ParameterNotFound(dynamic_cast 失败)
    CHECK_THROW(ep->get<int>("r.s"), ParameterNotFound);
    // 基础类型无子项: create/remove -> TypeNotSupport
    CHECK_THROW(ep->create("r.i.x"), TypeNotSupport);
    CHECK_THROW(ep->remove("r.i.x"), TypeNotSupport);
}

// ---- 字符串转义往返(json/toml/xml/yaml) ----

static void test_string_escape_roundtrip()
{
    auto ep = create<TByteRoot>("t");
    const std::string tricky = "a\"b\\c\td\ne";
    ep->set("t.s", tricky);

    auto ep2 = create<TByteRoot>("t2");
    ep2->from_json(ep->to_json());
    CHECK(ep2->get<std::string>("t2.s") == tricky);

    auto ep3 = create<TByteRoot>("t3");
    ep3->from_toml(ep->to_toml());
    CHECK(ep3->get<std::string>("t3.s") == tricky);

    auto ep4 = create<TByteRoot>("t4");
    ep4->from_xml(ep->to_xml());
    CHECK(ep4->get<std::string>("t4.s") == tricky);

    auto ep5 = create<TByteRoot>("t5");
    ep5->from_yaml(ep->to_yaml());
    CHECK(ep5->get<std::string>("t5.s") == tricky);
}

// ---- buffer/envar 各格式往返(既有用例只覆盖 json) ----

static void test_buffer_envar_all_formats()
{
    auto ep = create<TBasic>("t");
    const std::string raw = std::string("\x00\x01\x02\xFE\xFF", 5);
    ep->set("t.buf", raw);

    auto ep2 = create<TBasic>("t2");
    ep2->from_toml(ep->to_toml());
    auto back = ep2->get<buffer>("t2.buf");
    CHECK(back.size() == 5 && 0 == std::memcmp(back.data(), raw.data(), 5));

    auto ep3 = create<TBasic>("t3");
    ep3->from_yaml(ep->to_yaml());
    back = ep3->get<buffer>("t3.buf");
    CHECK(back.size() == 5 && 0 == std::memcmp(back.data(), raw.data(), 5));

    auto ep4 = create<TBasic>("t4");
    ep4->from_xml(ep->to_xml());
    back = ep4->get<buffer>("t4.buf");
    CHECK(back.size() == 5 && 0 == std::memcmp(back.data(), raw.data(), 5));

    // envar: 外部格式保留原始串, 各格式一致
    setenv("SERDES_TEST_ENV2", "/env2", 1);
    ep->from_json(R"({"env":"${SERDES_TEST_ENV2}/x"})");
    auto ep5 = create<TBasic>("t5");
    ep5->from_toml(ep->to_toml());
    CHECK(ep5->value().env.original() == "${SERDES_TEST_ENV2}/x");
    ep5->from_yaml(ep->to_yaml());
    CHECK(ep5->value().env.original() == "${SERDES_TEST_ENV2}/x");
    ep5->from_xml(ep->to_xml());
    CHECK(ep5->value().env.original() == "${SERDES_TEST_ENV2}/x");
}

// ---- XML 特殊 key(map key 数字开头/中文) ----

static void test_xml_special_map_key()
{
    auto ep = create<TXmlKeyRoot>("x");
    ep->from_json(R"({"m":{"1key":1,"中文":2,"ok":3}})");
    CHECK(ep->get<int>("x.m.1key") == 1);
    CHECK(ep->get<int>("x.m.中文") == 2);

    auto ep2 = create<TXmlKeyRoot>("x2");
    ep2->from_xml(ep->to_xml());
    CHECK(ep2->get<int>("x2.m.1key") == 1); // 非法标签名 -> param + name 属性
    CHECK(ep2->get<int>("x2.m.中文") == 2);
    CHECK(ep2->get<int>("x2.m.ok") == 3);
}

// ---- yaml null 字段(与 json/toml 对齐: 保持默认值) ----

static void test_yaml_null()
{
    auto ep = create<TBasic>("t");
    ep->from_yaml("i8: null\ni32: 7\ns: null\nb: null\nv: null");
    CHECK(ep->get<int8_t>("t.i8") == -1);
    CHECK(ep->get<int32_t>("t.i32") == 7);
    CHECK(ep->get<std::string>("t.s") == "Hi");
    CHECK(ep->get<bool>("t.b") == true);

    auto ep2 = create<TFileRoot>("t2");
    ep2->from_yaml("v: null");
    CHECK(ep2->value().v.size() == 2); // 容器整体为 null -> 不动(仍为默认 {1,2})
}

// ---- 64 位边界各格式往返 ----

static void test_int64_boundary_roundtrip()
{
    auto ep = create<TBasic>("t");
    ep->unsafe_value()->i64 = -9223372036854775807LL - 1;
    ep->unsafe_value()->ui64 = 18446744073709551615ULL;
    ep->commit_value_changes();

    // json
    auto ep2 = create<TBasic>("t2");
    ep2->from_json(ep->to_json());
    CHECK(ep2->get<int64_t>("t2.i64") == -9223372036854775807LL - 1);
    CHECK(ep2->get<uint64_t>("t2.ui64") == 18446744073709551615ULL);

    // yaml(fkYAML 0.5.0 起精确支持 int64/uint64 全域)
    auto ep3 = create<TBasic>("t3");
    ep3->from_yaml(ep->to_yaml());
    CHECK(ep3->get<int64_t>("t3.i64") == -9223372036854775807LL - 1);
    CHECK(ep3->get<uint64_t>("t3.ui64") == 18446744073709551615ULL);

    // xml
    auto ep4 = create<TBasic>("t4");
    ep4->from_xml(ep->to_xml());
    CHECK(ep4->get<int64_t>("t4.i64") == -9223372036854775807LL - 1);
    CHECK(ep4->get<uint64_t>("t4.ui64") == 18446744073709551615ULL);

    // toml: 整数即 int64, i64 双边界精确; ui64 max 超出 int64 会回绕, 属 toml 格式限制(不测)
    auto ep5 = create<TBasic>("t5");
    ep5->from_toml(ep->to_toml());
    CHECK(ep5->get<int64_t>("t5.i64") == -9223372036854775807LL - 1);
    ep->unsafe_value()->ui64 = 9223372036854775807ULL;
    ep->commit_value_changes();
    auto ep6 = create<TBasic>("t6");
    ep6->from_toml(ep->to_toml());
    CHECK(ep6->get<uint64_t>("t6.ui64") == 9223372036854775807ULL);
}

// ---- 空指针成员各格式往返(空值以 null/空元素表达) ----

static void test_null_ptr_roundtrip()
{
    auto ep = create<TPtr>("p");
    CHECK(ep->debug_string().find("nullsp = nullptr") != std::string::npos);

    auto ep2 = create<TPtr>("p2");
    ep2->from_yaml(ep->to_yaml());
    CHECK(ep2->debug_string().find("nullsp = nullptr") != std::string::npos);
    CHECK(ep2->get<int>("p2.sp.0.x") == 3); // 非空指针不受影响

    auto ep3 = create<TPtr>("p3");
    ep3->from_toml(ep->to_toml());
    CHECK(ep3->debug_string().find("nullsp = nullptr") != std::string::npos);
    CHECK(ep3->get<int>("p3.sp.0.x") == 3);

    auto ep4 = create<TPtr>("p4");
    ep4->from_xml(ep->to_xml());
    CHECK(ep4->debug_string().find("nullsp = nullptr") != std::string::npos);
    CHECK(ep4->get<int>("p4.sp.0.x") == 3);
}

// ---- 运行期字段裁剪: enable_serialize / enable_deserialize ----

static void test_skip_serialize()
{
    // 写跳过: 输出无该字段, 其余字段完好; PST_STRU 豁免(结构体缓存完整)
    auto ep = create<TFileRoot>("t");
    ep->set("t.i", "77");
    ep->set("t.s", "skipme");
    ep->enable_serialize("t.i", false);
    const std::string j = ep->to_json();
    CHECK(j.find("\"i\"") == std::string::npos);
    CHECK_STR_CONTAINS(j, "\"s\": \"skipme\"");
    CHECK(ep->value().i == 77);

    auto ep2 = create<TFileRoot>("t2");
    ep2->from_toml(ep->to_toml());
    CHECK(ep2->get<std::string>("t2.s") == "skipme");
    CHECK(ep2->get<int>("t2.i") == 1); // 缺失字段保持默认

    // 恢复后重新输出
    ep->enable_serialize("t.i", true);
    auto ep3 = create<TFileRoot>("t3");
    ep3->from_json(ep->to_json());
    CHECK(ep3->get<int>("t3.i") == 77);

    // 读跳过: 输入字段被忽略, 保持当前值; 其余字段正常解析
    auto ep4 = create<TFileRoot>("t4");
    ep4->set("t4.s", "keep");
    ep4->enable_deserialize("t4.s", false);
    ep4->from_json(R"({"s":"from input","i":5})");
    CHECK(ep4->get<std::string>("t4.s") == "keep");
    CHECK(ep4->get<int>("t4.i") == 5);

    // 实例隔离: 两实例开关互不影响
    auto epA = create<TFileRoot>("ta");
    auto epB = create<TFileRoot>("tb");
    epA->enable_serialize("ta.i", false);
    CHECK(epA->to_json().find("\"i\"") == std::string::npos);
    CHECK_STR_CONTAINS(epB->to_json(), "\"i\"");

    // yaml/xml 同
    auto ep5 = create<TFileRoot>("t5");
    ep5->enable_serialize("t5.s", false);
    CHECK(ep5->to_yaml().find("s:") == std::string::npos);
    CHECK(ep5->to_xml().find("<s>") == std::string::npos);
    CHECK_STR_CONTAINS(ep5->to_toml(), "i = 1");
}

static void test_skip_containers_and_validation()
{
    // 容器字段整体跳过
    auto ep = create<TStl>("s");
    ep->enable_serialize("s.vi", false);
    const std::string j = ep->to_json();
    CHECK(j.find("\"vi\"") == std::string::npos);
    CHECK_STR_CONTAINS(j, "\"ls\"");
    CHECK(ep->value().vi == std::vector<int>({ 1, 2, 3 })); // PST_STRU 豁免

    // 准入校验: 容器元素/元素内成员/指针内部节点/根 -> TypeNotSupport
    CHECK_THROW(ep->enable_serialize("s.vi.0", false), TypeNotSupport);
    CHECK_THROW(ep->enable_serialize("s.vleaf.0.x", false), TypeNotSupport);
    CHECK_THROW(ep->enable_deserialize("s.vi.0", false), TypeNotSupport);
    auto epp = create<TPtr>("p");
    CHECK_THROW(epp->enable_serialize("p.sp.0", false), TypeNotSupport);
    auto epr = create<TFileRoot>("r");
    CHECK_THROW(epr->enable_serialize("r", false), TypeNotSupport);
    CHECK_THROW(epr->enable_serialize("r.nope", false), ParameterNotFound);
    // 合法: vector<object> 字段本身与纯对象链成员
    ep->enable_serialize("s.vleaf", false);
    CHECK(ep->to_json().find("\"vleaf\"") == std::string::npos);
    ep->enable_serialize("s.vleaf", true);
    auto ep2 = create<TStl>("s2");
    ep2->enable_deserialize("s2.mleaf", false); // 读跳过按实例设置
    ep2->from_json(ep->to_json()); // 输入含 mleaf -> 被忽略
    CHECK(ep2->value().mleaf.size() == 1); // 保持默认值 {"L":{9,"z"}}
    CHECK(ep2->value().mleaf.at("L").x == 9);
    CHECK(ep2->value().mi.at("one") == 1); // 其余字段正常解析
}

static void test_skip_subtree()
{
    const std::string dir = testutil::make_dir("unit_skip_subtree");
    testutil::write_file(dir + "/sub.json", R"({"x":9,"y":"sub"})");

    auto ep = create<TSubtreeRoot>("r");
    ep->from_json("{\"i\":2,\"sub\":\"" + dir + "/sub.json\"}");
    CHECK(ep->get<int>("r.sub.x") == 9);

    // 写跳过: 主配置不输出路径, save 不落子文件
    ep->enable_serialize("r.sub", false);
    CHECK(ep->to_json().find("\"sub\"") == std::string::npos);
    ep->set("r.sub.x", "66");
    ep->set_sink_file(dir + "/main.json", ParameterSerdesType::PST_JSON);
    ep->save();
    CHECK_STR_CONTAINS(testutil::read_file(dir + "/main.json"), "\"i\": 2");
    CHECK(testutil::read_file(dir + "/main.json").find("\"sub\"") == std::string::npos);
    CHECK_STR_CONTAINS(testutil::read_file(dir + "/sub.json"), "\"x\":9"); // 子文件未被重写

    // 读跳过: 输入路径被忽略, 子树保持当前内容
    ep->enable_deserialize("r.sub", false);
    ep->from_json("{\"i\":3,\"sub\":\"" + dir + "/sub.json\"}");
    CHECK(ep->get<int>("r.i") == 3);
    CHECK(ep->get<int>("r.sub.x") == 66);

    // 恢复子树开关, 测试子树内部成员跳过
    ep->enable_serialize("r.sub", true);
    ep->enable_deserialize("r.sub", true);

    // 写跳过(子树内部成员): save 写子文件时跳过该字段
    ep->enable_serialize("r.sub.y", false);
    ep->set("r.sub.y", "savedY");
    ep->save();
    const auto sub_content = testutil::read_file(dir + "/sub.json");
    CHECK(sub_content.find("\"y\"") == std::string::npos);
    CHECK_STR_CONTAINS(sub_content, "\"x\": 66");

    // 子文件缺 y -> 重新 load 保持内存值
    ep->reload_subtree("r.sub", ParameterSerdesType::PST_JSON);
    CHECK(ep->get<std::string>("r.sub.y") == "savedY");
    CHECK(ep->get<int>("r.sub.x") == 66);

    // 读跳过(子树内部成员): 子文件里的字段被忽略, 保持内存值
    ep->enable_deserialize("r.sub.y", false);
    testutil::write_file(dir + "/sub.json", R"({"x":77,"y":"externalY"})");
    ep->reload_subtree("r.sub", ParameterSerdesType::PST_JSON);
    CHECK(ep->get<int>("r.sub.x") == 77); // 未跳过的字段正常更新
    CHECK(ep->get<std::string>("r.sub.y") == "savedY");
}

// ---- json null 统一语义: 保持当前值(定稿变更: 原为重置 T()) ----

static void test_json_null_keeps_value()
{
    // basic/buffer/envar/enum 四个分支逐一锁定
    auto ep = create<TBasic>("t");
    ep->set("t.i32", "42");
    ep->set("t.buf", "abc");
    setenv("SERDES_TEST_ENV3", "/env3", 1);
    ep->from_json(R"({"env":"${SERDES_TEST_ENV3}/x"})");
    ep->set("t.s", "keep");

    ep->from_json(R"({"i32":null,"buf":null,"env":null,"s":null})");
    CHECK(ep->get<int32_t>("t.i32") == 42);
    CHECK(ep->get<buffer>("t.buf") == std::string("abc"));
    CHECK(ep->value().env.original() == "${SERDES_TEST_ENV3}/x");
    CHECK(ep->get<std::string>("t.s") == "keep");

    // enum 分支
    auto epe = create<TEnumValid>("te");
    epe->set("te.c", "BLUE");
    epe->from_json(R"({"c":null})");
    CHECK(epe->get<TColor>("te.c") == TColor::BLUE);
}

// ---- xml 解析严格化(定稿变更: 原为解析失败保持原值, 现为抛 InvalidValueException) ----

static void test_xml_strict_parse()
{
    auto ep = create<TBasic>("t");
    CHECK_THROW(ep->from_xml("<t><i8>12abc</i8></t>"), InvalidValueException); // 尾部垃圾
    CHECK_THROW(ep->from_xml("<t><i8>300</i8></t>"), InvalidValueException);   // 越界
    CHECK_THROW(ep->from_xml("<t><b>yes</b></t>"), InvalidValueException);     // bool 非法串
    // 合法值照常
    ep->from_xml("<t><i8>-128</i8><b>1</b></t>");
    CHECK(ep->get<int8_t>("t.i8") == -128);
    CHECK(ep->get<bool>("t.b") == true);
}

// ---- 浮点 nan/inf/溢出边界: 字符串解析严格化 + toml/yaml/xml 往返 ----

static void test_float_nan_inf_boundary()
{
    auto ep = create<TBasic>("t");

    // 字符串解析: nan/inf 可反读; float 溢出/尾部垃圾拒绝
    ep->set("t.d", "inf");
    CHECK(std::isinf(ep->get<double>("t.d")));
    ep->set("t.d", "-inf");
    CHECK(std::isinf(ep->get<double>("t.d")));
    ep->set("t.d", "nan");
    CHECK(std::isnan(ep->get<double>("t.d")));
    CHECK_THROW(ep->set("t.f", "1e40"), InvalidValueException);  // float 溢出(修复: 曾静默 inf)
    CHECK_THROW(ep->set("t.f", "1.5x"), InvalidValueException);  // 尾部残留
    CHECK_THROW(ep->set("t.d", "4.9e-324"), InvalidValueException); // 下溢 ERANGE
    ep->set("t.f", "inf");
    CHECK(std::isinf(ep->get<float>("t.f")));

    // toml: nan/inf 原生支持, 往返精确
    ep->unsafe_value()->d = std::numeric_limits<double>::infinity();
    ep->unsafe_value()->f = -std::numeric_limits<float>::infinity();
    ep->commit_value_changes();
    const std::string toml = ep->to_toml();
    CHECK_STR_CONTAINS(toml, "inf");
    auto ep2 = create<TBasic>("t2");
    ep2->from_toml(toml);
    CHECK(std::isinf(ep2->value().d) && ep2->value().d > 0);
    CHECK(std::isinf(ep2->value().f) && ep2->value().f < 0);

    // yaml: .inf/.nan 往返
    auto ep3 = create<TBasic>("t3");
    ep3->from_yaml(ep->to_yaml());
    CHECK(std::isinf(ep3->value().d));
    CHECK(std::isinf(ep3->value().f));

    // xml: Converter to_string -> strtod 往返
    auto ep4 = create<TBasic>("t4");
    ep4->from_xml(ep->to_xml());
    CHECK(std::isinf(ep4->value().d));

    // json: nlohmann 将非有限值序列化为 null -> 保持当前值(格式限制, 语义=读跳过)
    auto ep5 = create<TBasic>("t5");
    ep5->set("t5.d", "nan");
    const std::string j5 = ep5->to_json();
    CHECK_STR_CONTAINS(j5, "\"d\": null");
    ep5->set("t5.d", "42");
    ep5->from_json(j5);
    CHECK(ep5->get<double>("t5.d") == 42); // null -> 保持当前值
}

int main()
{
    test_numeric_string_parsing();
    test_buffer_plain_text();
    test_toml_null();
    test_yaml_null();
    test_int64_boundary_roundtrip();
    test_null_ptr_roundtrip();
    test_comments_output();
    test_root_comment_and_hidden_param();
    test_create_with_defval();
    test_ptr_create_remove();
    test_container_edit_and_roundtrip();
    test_enum_verinfo();
    test_member_inform();
    test_command_line_foreign_and_eq();
    test_unknown_and_type_mismatch();
    test_string_escape_roundtrip();
    test_buffer_envar_all_formats();
    test_xml_special_map_key();
    test_skip_serialize();
    test_skip_containers_and_validation();
    test_skip_subtree();
    test_json_null_keeps_value();
    test_xml_strict_parse();
    test_float_nan_inf_boundary();
    std::cout << "[OK] coverage" << std::endl;
    return 0;
}
