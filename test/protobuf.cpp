#include "definitions.hpp"
#include "util.hpp"

#include <cstring>

using namespace xvorin::serdes;

// protobuf 后端: pbdef 文本/pbtxt/pbbin/pbdbstr 往返、package、subtree 与容器、envar/buffer 映射

static void test_pbdef()
{
    auto ep = create<TBasic>("t");
    const std::string def = ep->to_pbdef();
    CHECK_STR_CONTAINS(def, "syntax = \"proto3\";");
    CHECK_STR_CONTAINS(def, "int32 i8 = 1;");
    CHECK_STR_CONTAINS(def, "double d = 10;");
    CHECK_STR_CONTAINS(def, "bytes buf = 13;"); // buffer -> bytes
    CHECK_STR_CONTAINS(def, "string env = 14;"); // envar -> string

    auto ep2 = create<TStl>("s");
    const std::string def2 = ep2->to_pbdef();
    CHECK_STR_CONTAINS(def2, "repeated int32 vi = 1;");
    CHECK_STR_CONTAINS(def2, "map<string, int32> mi = 3;");
    CHECK_STR_CONTAINS(def2, "repeated string ls = 2;");
}

static void test_pbtxt_pbbin_roundtrip()
{
    auto ep = create<TStl>("s");
    ep->set("s.vi.1", "20");
    ep->set("s.mleaf.L.x", "8");
    ep->create("s.vleaf.2");
    ep->set("s.vleaf.2.x", "5");

    const std::string pbtxt = ep->to_pbtxt();
    CHECK_STR_CONTAINS(pbtxt, "vi: 1\nvi: 20\nvi: 3");

    // pbtxt 往返
    auto ep2 = create<TStl>("s2");
    ep2->from_pbtxt(pbtxt);
    CHECK(ep2->get<int>("s2.vi.1") == 20);
    CHECK(ep2->get<int>("s2.mleaf.L.x") == 8);
    CHECK(ep2->get<int>("s2.vleaf.2.x") == 5);

    // pbbin 往返
    auto ep3 = create<TStl>("s3");
    ep3->from_pbbin(ep->to_pbbin());
    CHECK(ep3->get<int>("s3.vi.1") == 20);
    CHECK(ep3->get<std::string>("s3.mek.RED") == "red");

    // pbdbstr
    CHECK_STR_CONTAINS(ep->to_pbdbstr(), "vi: 1");
}

static void test_pb_package()
{
    auto ep = create<TLeaf>("l");
    ep->set_package("serdes.test");
    CHECK(ep->package() == "serdes.test");
    CHECK_STR_CONTAINS(ep->to_pbdef(), "package serdes.test;");
    // 换 package 后 pbtxt 仍可往返
    const std::string pbtxt = ep->to_pbtxt();
    auto ep2 = create<TLeaf>("l2");
    ep2->set_package("serdes.test");
    ep2->from_pbtxt(pbtxt);
    CHECK(ep2->get<int>("l2.x") == 1);
}

static void test_pb_subtree()
{
    const std::string dir = testutil::make_dir("unit_pb_subtree");
    testutil::write_file(dir + "/sub.json", R"({"x":9,"y":"pb"})");

    auto ep = create<TSubtreeRoot>("r");
    ep->from_json(R"({"i":2,"sub":"/tmp/serdes_test/unit_pb_subtree/sub.json",
        "subs":["/tmp/serdes_test/unit_pb_subtree/sub.json"],
        "submap":{"a":"/tmp/serdes_test/unit_pb_subtree/sub.json"}})");

    // subtree 在 proto 里是 string 字段, 容器生成 repeated string / map<string,string>
    const std::string def = ep->to_pbdef();
    CHECK_STR_CONTAINS(def, "string sub = 2;");
    CHECK_STR_CONTAINS(def, "repeated string subs = 3;");
    CHECK_STR_CONTAINS(def, "map<string, string> submap = 4;");

    // pbtxt: 只传路径, 对端 from_pbtxt 恢复 path
    const std::string pbtxt = ep->to_pbtxt();
    CHECK_STR_CONTAINS(pbtxt, "sub: \"/tmp/serdes_test/unit_pb_subtree/sub.json\"");

    auto ep2 = create<TSubtreeRoot>("r2");
    ep2->from_pbtxt(pbtxt);
    CHECK(ep2->value().sub._subtree_sink_path_ == dir + "/sub.json");
    CHECK(ep2->value().submap.at("a")._subtree_sink_path_ == dir + "/sub.json");
    CHECK(ep2->value().subs.size() == 1 && ep2->value().subs[0]._subtree_sink_path_ == dir + "/sub.json");

    // pbbin 往返同样恢复 path
    auto ep3 = create<TSubtreeRoot>("r3");
    ep3->from_pbbin(ep->to_pbbin());
    CHECK(ep3->value().sub._subtree_sink_path_ == dir + "/sub.json");

    // 内联模式: protobuf 生成嵌套 message(subtree_inline), 输出子树内容对象而非路径
    ep->enable_subtree_inline(true);
    const std::string def_inline = ep->to_pbdef();
    CHECK_STR_CONTAINS(def_inline, "message TLeaf {");
    CHECK_STR_CONTAINS(def_inline, "TLeaf sub = 2;");
    CHECK_STR_CONTAINS(def_inline, "repeated TLeaf subs = 3;");
    CHECK_STR_CONTAINS(def_inline, "map<string, TLeaf> submap = 4;");

    const std::string pbtxt_inline = ep->to_pbtxt();
    CHECK_STR_CONTAINS(pbtxt_inline, "sub {\n  x: 9"); // 子树内容以内嵌 message 输出
    CHECK_STR_CONTAINS(pbtxt_inline, "subs {\n  x: 9");

    // 内联往返: 对端同样开启 inline 读回子树内容
    auto ep4 = create<TSubtreeRoot>("r4");
    ep4->enable_subtree_inline(true);
    ep4->from_pbtxt(pbtxt_inline);
    CHECK(ep4->get<int>("r4.sub.x") == 9);
    CHECK(ep4->get<int>("r4.subs.0.x") == 9);
    CHECK(ep4->get<int>("r4.submap.a.x") == 9);

    // 关闭: schema 重建回 string 字段 + 路径传输
    ep->enable_subtree_inline(false);
    CHECK_STR_CONTAINS(ep->to_pbdef(), "string sub = 2;");
    CHECK_STR_CONTAINS(ep->to_pbtxt(), "sub: \"/tmp/serdes_test/unit_pb_subtree/sub.json\"");
}

// TStl 全字段 pbtxt/pbbin 往返: 嵌套 STL(vvi/mvi)、map<enum,string>(mek)、unordered 容器(uss/umis)
static void test_pb_full_stl_roundtrip()
{
    auto ep = create<TStl>("s");

    // pbtxt 往返(全字段)
    auto ep2 = create<TStl>("s2");
    ep2->from_pbtxt(ep->to_pbtxt());
    const auto v2 = ep2->value();
    CHECK(v2.vi == std::vector<int>({ 1, 2, 3 }));
    CHECK(v2.ls == std::list<std::string>({ "a", "b" }));
    CHECK(v2.mi.size() == 2 && v2.mi.at("one") == 1 && v2.mi.at("two") == 2);
    CHECK(v2.umis.size() == 2 && v2.umis.at(1) == "u1" && v2.umis.at(2) == "u2");
    CHECK(v2.si == std::set<int>({ 5, 6 }));
    CHECK(v2.uss.size() == 2 && v2.uss.count("x") == 1 && v2.uss.count("y") == 1);
    CHECK(v2.vvi.size() == 2 && v2.vvi[0] == std::vector<int>({ 1, 2 }) && v2.vvi[1] == std::vector<int>({ 3 }));
    CHECK(v2.mvi.size() == 1 && v2.mvi.at("k") == std::vector<int>({ 7, 8 }));
    CHECK(v2.vleaf.size() == 2 && v2.vleaf[0].x == 1 && v2.vleaf[1].y == "b");
    CHECK(v2.mleaf.size() == 1 && v2.mleaf.at("L").x == 9 && v2.mleaf.at("L").y == "z");
    CHECK(v2.mek.size() == 1 && v2.mek.at(TColor::RED) == "red"); // map<enum,string> key 走名字

    // pbbin 往返(同字段)
    auto ep3 = create<TStl>("s3");
    ep3->from_pbbin(ep->to_pbbin());
    const auto v3 = ep3->value();
    CHECK(v3.vvi.size() == 2 && v3.vvi[1] == std::vector<int>({ 3 }));
    CHECK(v3.mvi.size() == 1 && v3.mvi.at("k") == std::vector<int>({ 7, 8 }));
    CHECK(v3.mleaf.size() == 1 && v3.mleaf.at("L").y == "z");
    CHECK(v3.mek.size() == 1 && v3.mek.at(TColor::RED) == "red");
}

// 未注册名字的枚举值: 序列化跳过字段, 不再 SetEnum(nullptr) 崩溃
struct PbEnumRoot {
    TColor c = TColor::RED;
};
DEFINE_PARAM(PbEnumRoot, c, "c")

static void test_pb_unregistered_enum()
{
    auto ep = create<PbEnumRoot>("pe");
    ep->unsafe_value()->c = static_cast<TColor>(99); // 无 DEFINE_ENUM 注册的值
    ep->commit_value_changes();

    // 修复前: FindValueByName("") -> nullptr -> SetEnum(nullptr) 崩溃
    const std::string pbtxt = ep->to_pbtxt();
    CHECK(pbtxt.find("c:") == std::string::npos); // 字段被跳过

    auto ep2 = create<PbEnumRoot>("pe2");
    ep2->from_pbtxt(pbtxt); // 读回无该字段 -> 保持默认 RED
    CHECK(ep2->get<TColor>("pe2.c") == TColor::RED);

    ep->to_pbbin(); // 二进制方向同样不崩
}

// 运行期字段裁剪: write-skip 同步裁剪 schema(按 index 现生成), pbtxt 无字段;
// read-skip 时 schema 仍在(接受输入), 解析忽略该字段保持默认值
static void test_pb_skip()
{
    auto ep = create<TLeaf>("l");
    ep->enable_serialize("l.x", false);
    ep->set("l.x", "5");
    const std::string pbtxt = ep->to_pbtxt();
    CHECK(pbtxt.find("x:") == std::string::npos);
    CHECK_STR_CONTAINS(pbtxt, "y:");
    CHECK(ep->to_pbdef("l").find("int32 x") == std::string::npos); // 按 index 现生成
    CHECK_STR_CONTAINS(ep->to_pbdef(), "int32 x"); // 无参重载为构造期快照, 不随开关变化

    auto ep2 = create<TLeaf>("l2");
    ep2->enable_deserialize("l2.x", false);
    ep2->from_pbtxt(ep->to_pbtxt());
    CHECK(ep2->get<int>("l2.x") == 1); // 保持默认
    CHECK(ep2->get<std::string>("l2.y") == "y");

    auto ep3 = create<TLeaf>("l3");
    ep3->enable_deserialize("l3.x", false);
    ep3->from_pbtxt("x: 7\ny: \"pb\""); // 输入含 x -> 读跳过
    CHECK(ep3->get<int>("l3.x") == 1);
    CHECK(ep3->get<std::string>("l3.y") == "pb");
}

int main()
{
    test_pbdef();
    test_pbtxt_pbbin_roundtrip();
    test_pb_package();
    test_pb_subtree();
    test_pb_full_stl_roundtrip();
    test_pb_unregistered_enum();
    test_pb_skip();
    std::cout << "[OK] protobuf" << std::endl;
    return 0;
}
