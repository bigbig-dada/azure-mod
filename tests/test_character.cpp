#include "apmod/character.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>

using apmod::prepare_character;
using apmod::prepare_character_parts;
using apmod::ResidentSet;

namespace {

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "] " #cond "\n"; \
        std::exit(EXIT_FAILURE); \
    } \
} while (false)

using Bytes = std::vector<std::uint8_t>;
using Result = apmod::Result<apmod::CharacterModel>;

void expect_error(const Result& result, const std::string& error) {
    CHECK(!result.ok);
    if (result.error.find(error) == std::string::npos) {
        std::cerr << "Expected '" << error << "', got '" << result.error << "'\n";
        std::exit(EXIT_FAILURE);
    }
    CHECK(result.value.vertices.empty() && result.value.indices.empty());
    CHECK(result.value.bones.empty() && result.value.skin.empty());
}

bool close_to(float value, float expected) {
    return std::abs(value - expected) < 1e-6f;
}

void put_word(Bytes& bytes, std::size_t offset, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) bytes.at(offset + i) = static_cast<std::uint8_t>(value >> (8*i));
}

void put_float(Bytes& bytes, std::size_t field, float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    put_word(bytes, field * 4, bits);
}

apmod::ResidentAsset texture(const char* name) {
    Bytes data(136);
    put_word(data, 0, 0x20534444); // DDS
    data[4] = 124;
    data[12] = data[16] = 4;
    data[76] = 32;
    data[80] = 4;
    put_word(data, 84, 0x31545844); // DXT1
    const auto image = apmod::parse_dds(data);
    CHECK(image.ok);
    return {name, data, image.value};
}

const std::string quad = "v 3 -2 7\nv 7 -2 7\nv 7 6 7\nv 3 6 7\n"
                         "vt 0 .25\nvt 1 0\nvt 1 1\nvt .25 .75\n";

ResidentSet fixture() {
    const float fields[] = {
         6, 11, 17, 0, 3, 4, .125f, .25f,
        14, 11, 23, 0, 3, 4, 1, 0,
        13, 15, 16, 0, 3, 4, 1, 1,
         7, 15, 24, 0, 3, 4, 0, 1
    };
    Bytes vb(sizeof(fields)), ib(24);
    for (std::size_t i = 0; i < sizeof(fields) / 4; ++i) put_float(vb, i, fields[i]);
    const std::uint32_t indices[] = {0, 1, 2, 1, 3, 2};
    for (std::size_t i = 0; i < 6; ++i) put_word(ib, i * 4, indices[i]);
    const auto obj = "\xef\xbb\xbf# exported\r\nmtllib ignored.mtl\no mesh\ng body\ns off\n" +
                     quad + "usemtl skin\r\nf -4/1\t-3/2 -2/3 -1/4 # quad";
    ResidentSet set;
    set.assets = {{"a.Vb", vb, {}}, {"b.OBJ", {obj.begin(), obj.end()}, {}}, texture("b.DdS"),
                  {"other.buf", {0}, {}}, {"a.iB", ib, {}}, texture("a.dds")};
    set.mods = {{"A", {3, 4, 5, 0}}, {"B", {2, 1}}};
    return set;
}

void test_slots() {
    const auto set = fixture();
    const auto a = prepare_character(set, 0);
    const auto b = prepare_character(set, 1);
    CHECK(a.ok && b.ok && a.value.texture == 5 && b.value.texture == 2);
    CHECK(a.value.vertices.size() == 4 && b.value.vertices.size() == 4);
    CHECK(a.value.bones.empty() && a.value.skin.empty());
    CHECK(b.value.bones.empty() && b.value.skin.empty());
    CHECK(a.value.indices == std::vector<std::uint32_t>({0, 1, 2, 1, 3, 2}));
    CHECK(b.value.indices == std::vector<std::uint32_t>({0, 1, 2, 0, 2, 3}));
    // Center (10, 13, 20), radius 5 (not the bounding box corner), half-height 2.
    const auto& v = a.value.vertices[0];
    CHECK(close_to(v.position[0], -.688f) && close_to(v.position[1], -.344f));
    CHECK(close_to(v.position[2], -.516f));
    CHECK(close_to(v.normal[1], .6f) && close_to(v.normal[2], .8f));
    CHECK(v.uv[0] == .125f && v.uv[1] == .25f);
    for (const auto& corner : a.value.vertices)
        CHECK(close_to(std::hypot(corner.position[0], corner.position[2]), .86f));
    const auto& q = b.value.vertices[0];
    CHECK(close_to(q.position[0], -.43f) && close_to(q.position[1], -.86f) && q.position[2] == 0);
    CHECK(q.uv[1] == .75f && b.value.vertices[2].uv[1] == 0);
    for (const auto& corner : b.value.vertices) CHECK(corner.normal[2] == 1);
    CHECK(prepare_character(set, 0).value.texture == 5);
    expect_error(prepare_character(set, 2), "slot");
}

void test_selection_errors() {
    auto set = fixture();
    const auto select = [&](std::vector<std::size_t> assets) {
        set.mods[0].assets = assets;
        return prepare_character(set, 0);
    };
    expect_error(select({0, 4, 6}), "asset index");
    CHECK(prepare_character(set, 1).ok);
    expect_error(select({0, 3, 4}), "missing DDS");
    expect_error(select({1, 2, 5}), "multiple .dds");
    expect_error(select({1, 2, 1}), "multiple .obj");
    expect_error(select({0, 4, 5, 0}), "multiple .vb");
    expect_error(select({0, 4, 5, 4}), "multiple .ib");
    expect_error(select({1, 2, 0}), "mix");
    expect_error(select({1, 2, 4}), "mix");
    expect_error(select({5, 3}), ".obj");
    expect_error(select({0, 5}), ".ib");
    expect_error(select({4, 5}), ".vb");
    set.assets[2].bytes.pop_back();
    expect_error(select({1, 2}), "DDS mip");
    set.assets[2].dds->mips.clear();
    expect_error(select({1, 2}), "DDS layout");
    set.assets[2].dds.reset();
    expect_error(select({1, 2}), "DDS layout");
}

void test_buffers() {
    auto set = fixture();
    const auto load = [&] { return prepare_character(set, 0); };
    auto& vb = set.assets[0].bytes;
    auto& ib = set.assets[4].bytes;
    const auto original = vb;
    // Exactly collinear before scaling; rounding to float can create spurious area.
    for (std::size_t i = 0; i < 4; ++i) {
        const float x = static_cast<float>(i);
        put_float(vb, 8*i, x);
        put_float(vb, 8*i + 1, 3*x);
        put_float(vb, 8*i + 2, 0);
    }
    expect_error(load(), "degenerate");
    vb = original;
    const float large = std::numeric_limits<float>::max();
    put_float(vb, 0, -large);
    put_float(vb, 8, large);
    put_float(vb, 4, large);
    const auto wide = load();
    CHECK(wide.ok && close_to(wide.value.vertices[1].position[0], .86f));
    CHECK(close_to(wide.value.vertices[0].normal[1], 1));
    for (auto field : {0, 5, 7}) {
        vb = original;
        put_float(vb, field, std::numeric_limits<float>::infinity());
        expect_error(load(), "non-finite");
    }
    put_float(vb, 7, std::numeric_limits<float>::quiet_NaN());
    expect_error(load(), "non-finite");
    vb = original;
    put_float(vb, 4, 0);
    put_float(vb, 5, 0);
    expect_error(load(), "normal");
    vb.pop_back();
    expect_error(load(), ".vb");
    vb.clear();
    expect_error(load(), ".vb");
    vb = original;
    put_word(ib, 20, 4);
    expect_error(load(), "out of range");
    put_word(ib, 20, 0x80000000);
    expect_error(load(), "out of range");
    ib.assign(12, 0);
    expect_error(load(), "degenerate");
    ib.resize(8);
    expect_error(load(), ".ib");
    ib.clear();
    expect_error(load(), ".ib");
}

ResidentSet rig(std::uint32_t count) {
    auto set = fixture();
    Bytes data{'A', 'P', 'S', '1'};
    data.resize(12 + count * 20);
    put_word(data, 4, count);
    put_word(data, 8, 4);
    constexpr float pi = 3.14159265f;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto field = 3 + 5*i;
        put_word(data, field * 4, i == 0 ? UINT32_MAX : i - 1);
        put_float(data, field + 1, i == 0 ? 11 : 13);
        put_float(data, field + 2, 15);
        put_float(data, field + 3, i == 0 ? 20 : 16);
        put_float(data, field + 4, i == 0 ? pi : i == 1 ? -pi : 0);
    }
    const auto last = static_cast<std::uint8_t>(count - 1);
    for (int i = 0; i < 4; ++i) data.insert(data.end(), {0, last, 0, 0, 127, 128, 0, 0});
    set.mods[0].assets.push_back(set.assets.size());
    set.assets.push_back({"a.SkIn", data, {}});
    return set;
}

void check_matrix(const apmod::BoneMatrix& matrix, float c, float s, float tx, float ty) {
    const float expected[3][4] = {{c, -s, 0, tx}, {s, c, 0, ty}, {0, 0, 1, 0}};
    for (int r = 0; r < 3; ++r)
        for (int j = 0; j < 4; ++j) CHECK(close_to(matrix.rows[r][j], expected[r][j]));
}

void test_skin() {
    static_assert(apmod::max_bones == 64 && sizeof(apmod::BoneMatrix) == 48);
    CHECK(prepare_character(rig(1), 0).ok);
    auto set = rig(64);
    put_word(set.assets.back().bytes, 12 + 63*20, 0); // Last bone branches off the root.
    const auto result = prepare_character(set, 0);
    CHECK(result.ok);
    const auto& model = result.value;
    CHECK(model.skin.size() == 4 && model.bones.size() == 64 && model.texture == 5);
    CHECK(model.skin[3].joints[1] == 63 && model.skin[3].weights[1] == 128);
    CHECK(model.bones[0].parent == -1 && model.bones[1].parent == 0);
    for (int i = 0; i < 3; ++i)
        CHECK(model.bones[1].pivot[i] == model.vertices[2].position[i]);

    apmod::BonePalette palette{};
    apmod::build_palette(model.bones, .5f, palette);
    // Opposite quarter turns about distinct pivots compose to a translation.
    check_matrix(palette[0], 0, 1, .516f, .172f);
    check_matrix(palette[1], 1, 0, -.344f, .344f);
    check_matrix(palette[62], 1, 0, -.344f, .344f);
    check_matrix(palette.back(), 0, 1, .516f, .172f);
    apmod::build_palette(model.bones, -.5f, palette);
    check_matrix(palette[0], 0, -1, -.172f, .516f);
    check_matrix(palette[1], 1, 0, -.344f, -.344f);
    apmod::build_palette(model.bones, 2, palette);
    check_matrix(palette[0], -1, 0, .344f, .688f);
    apmod::build_palette(model.bones, 0, palette);
    for (const auto& m : palette) check_matrix(m, 1, 0, 0, 0);
}

void test_skin_errors() {
    auto set = rig(2);
    auto& data = set.assets.back().bytes;
    const auto valid = data;
    const auto reject = [&](const char* message) {
        expect_error(prepare_character(set, 0), message);
        data = valid;
    };
    for (std::size_t n = 0; n < valid.size(); ++n) {
        data.resize(n);
        reject(".skin");
    }
    data.push_back(0);
    reject("size");
    data[3] = '2';
    reject("APS1");
    put_word(data, 4, 0);
    reject("bone count");
    expect_error(prepare_character(rig(65), 0), "bone count");
    put_word(data, 8, UINT32_MAX);
    reject("vertex count");
    for (auto parent : {0u, 1u, 0xfffffffeu}) {
        put_word(data, 12, parent);
        reject("parent");
    }
    for (float value : {3.15f, -3.15f, std::numeric_limits<float>::quiet_NaN()}) {
        put_float(data, 12, value);
        reject("angle");
    }
    for (float value : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::max()}) {
        put_float(data, 11, value);
        reject("pivot");
    }
    data[52] = 2;
    reject("joint");
    data[data.size() - 5] = 255; // Even a zero-weight lane must have a valid index.
    reject("joint");
    data[56] = 126;
    reject("weights");
    data[58] = data[59] = 128; // 511 must not wrap to 255.
    reject("weights");
    set.mods[0].assets.push_back(set.assets.size() - 1);
    reject("multiple .skin");
    set.mods[1].assets.push_back(set.assets.size() - 1);
    expect_error(prepare_character(set, 1), ".obj");
}

void test_obj() {
    auto set = fixture();
    const auto load = [&](const std::string& text) {
        set.assets[1].bytes.assign(text.begin(), text.end());
        return prepare_character(set, 1);
    };
    const auto two = load(quad + "vn +3e0 4 0\nf 1/2/1 2/3/-1 3/4/1\nf 1/1 4/4 3/3\n");
    CHECK(two.ok && two.value.indices.size() == 6 && two.value.vertices.size() == 6);
    const auto& v = two.value.vertices;
    CHECK(close_to(v[0].normal[0], .6f) && close_to(v[0].normal[1], .8f));
    CHECK(v[3].normal[2] == -1 && v[0].uv[0] == 1 && v[3].uv[0] == 0);
    // A concave quad needs the other diagonal to keep both triangles front-facing.
    const auto concave = load(quad + "v 4 2 7\nf 1/1 5/2 3/3 4/4");
    CHECK(concave.ok && concave.value.indices.size() == 6);
    CHECK(concave.value.vertices.at(0).normal[2] == 1);
    expect_error(load(""), "empty");
    expect_error(load(quad), "no faces");
    expect_error(load(quad + "usemtl a\nusemtl b"), "multiple materials");
    expect_error(load(quad + "l 1 2"), "unsupported");
    expect_error(load(std::string(4097, 'x')), "too long");
    expect_error(load(std::string("v\0", 2)), "NUL");
    expect_error(load("v nan 0 0"), "finite");
    expect_error(load("vt 1e500 1"), "finite");
    expect_error(load("v 0 0 0 1"), "line 1");
    expect_error(load("vn 0 0 0"), "zero normal");
    expect_error(load(quad + "f 1/1 2/2"), "triangle");
    expect_error(load(quad + "f 1/1 2/2 3/3 4/4 1/1"), "quads");
    expect_error(load(quad + "f 1/1 1/2 3/3"), "degenerate");
    expect_error(load(quad + "f 1/1 3/3 2/2 4/4"), "quad");
    expect_error(load(quad + "f 1/1 2/2 3/3/"), "incomplete");
    expect_error(load(quad + "f 1/1 2/2 3/3/1"), "inconsistent");
    expect_error(load(quad + "f 1/1/2 2/2/2 3/3/2"), "normal index");
    for (const auto ref : {"1", "1//1", "1/0", "1/5", "1/1x"})
        expect_error(load(quad + "f " + ref + " 2/2 3/3"), "UV");
    for (const auto ref : {"0/1", "5/1", "-5/1", "9999999999999/1"})
        expect_error(load(quad + "f " + ref + " 2/2 3/3"), "position index");
}

void test_multiple_parts() {
    const std::string body = quad + "f 1/1 2/2 3/3 4/4\n";
    const std::string head = "v 13 0 7\nv 17 0 7\nv 17 8 7\nv 13 8 7\n"
                             "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
                             "f 1/1 2/2 3/3 4/4\n";
    ResidentSet set;
    set.assets = {{"body.obj", {body.begin(), body.end()}, {}},
                  {"head.obj", {head.begin(), head.end()}, {}},
                  texture("body.dds"), texture("head.dds")};
    set.mods = {{"Multi", {0, 1, 2, 3}}};
    auto result = prepare_character_parts(set, 0);
    if (!result.ok) std::cerr << "multi-part error: " << result.error << '\n';
    CHECK(result.ok && result.value.parts.size() == 2 && result.value.vertices.empty());
    CHECK(result.value.parts[0].texture == 2 && result.value.parts[1].texture == 3);
    CHECK(result.value.vertex_count() == 8 && result.value.index_count() == 12);
    double body_x = 0, head_x = 0;
    for (const auto& vertex : result.value.parts[0].vertices) body_x += vertex.position[0];
    for (const auto& vertex : result.value.parts[1].vertices) head_x += vertex.position[0];
    CHECK(body_x / 4 < head_x / 4);

    set.assets = {{"body.obj", {body.begin(), body.end()}, {}},
                  {"head.obj", {head.begin(), head.end()}, {}}, texture("shared.dds")};
    set.mods[0].assets = {0, 1, 2};
    result = prepare_character_parts(set, 0);
    CHECK(result.ok && result.value.parts.size() == 2);
    CHECK(result.value.parts[0].texture == 2 && result.value.parts[1].texture == 2);

    set.assets = {{"body.obj", {body.begin(), body.end()}, {}},
                  {"head.obj", {head.begin(), head.end()}, {}}, texture("body.dds"), texture("other.dds")};
    set.mods[0].assets = {0, 1, 2, 3};
    CHECK(!prepare_character_parts(set, 0).ok);

    const auto base = fixture();
    set.assets = {base.assets[0], base.assets[4], base.assets[5],
                  base.assets[0], base.assets[4], base.assets[5]};
    set.assets[0].path = "body.vb";
    set.assets[1].path = "body.ib";
    set.assets[2].path = "body.dds";
    set.assets[3].path = "head.vb";
    set.assets[4].path = "head.ib";
    set.assets[5].path = "head.dds";
    set.mods[0].assets = {0, 1, 2, 3, 4, 5};
    result = prepare_character_parts(set, 0);
    CHECK(result.ok && result.value.parts.size() == 2 && !result.value.rigged());

    // Single-part VB/IB meshes with differing stems must preserve single-part compatibility.
    set.assets = {base.assets[0], base.assets[4], base.assets[5]};
    set.assets[0].path = "verts.vb";
    set.assets[1].path = "indices.ib";
    set.assets[2].path = "diffuse.dds";
    set.mods[0].assets = {0, 1, 2};
    result = prepare_character_parts(set, 0);
    CHECK(result.ok && result.value.parts.empty() && result.value.vertex_count() == 4);
}

} // namespace

int main() {
    test_slots();
    test_selection_errors();
    test_buffers();
    test_skin();
    test_skin_errors();
    test_obj();
    test_multiple_parts();
    std::cout << "Character tests passed\n";
}
