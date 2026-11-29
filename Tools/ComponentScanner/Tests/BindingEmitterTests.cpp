// The binding generators end to end (--emit-native, --emit-csharp): the native and the C# binding of
// a fixture script API with every shape the generators emit, byte for byte against the committed
// files of Fixtures/Bindings/Expected, the refusal of each declaration they cannot emit, and a span of
// numbers of every element kind, in and out.
#include "ComponentScanner.h"

#include "TestTempDir.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace
{

const fs::path kFixture = fs::path(GE_COMPONENT_SCANNER_FIXTURES_DIR) / "Bindings";

std::string ReadFile(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

std::string Utf8Text(const fs::path& path)
{
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

} // namespace

TEST(ScriptBindings, NativeAndCSharpBindingsOfTheProbeAreTheGoldens)
{
    GameEngine::TestUtils::ScopedTempDir scratch(GameEngine::TestUtils::MakeUniqueTempDirectory("ComponentScannerBindings"));
    const fs::path native = scratch.Path() / "native";
    const fs::path csharp = scratch.Path() / "csharp";
    fs::create_directories(native);
    std::ofstream(native / "Removed.script.gen.cpp") << "";
    std::ostringstream out;
    std::ostringstream err;

    const int exitCode = GameEngine::ComponentScanner::Run(
        {"--api-modules", Utf8Text(kFixture / "Good"), "--emit-api", Utf8Text(scratch.Path() / "api"), "--emit-native",
         Utf8Text(native), "--emit-csharp", Utf8Text(csharp)},
        out, err);

    ASSERT_EQ(0, exitCode) << err.str();
    for (const char* file : {"Probe.script.gen.h", "Probe.script.gen.cpp"})
        EXPECT_EQ(ReadFile(kFixture / "Expected" / file), ReadFile(native / file)) << file;
    EXPECT_EQ(ReadFile(kFixture / "Expected" / "Probe.g.cs"), ReadFile(csharp / "Probe.g.cs"));
    EXPECT_FALSE(fs::exists(native / "Removed.script.gen.cpp")) << "a module that is gone leaves no binding behind";
}

// The slice-1 fixture holds every kind of the description; the generators refuse the ones they do
// not emit, with the header's path as the scanner prints it, the line and the fix, and write nothing.
TEST(ScriptBindings, RefusesWhatTheGeneratorsDoNotEmit)
{
    GameEngine::TestUtils::ScopedTempDir scratch(GameEngine::TestUtils::MakeUniqueTempDirectory("ComponentScannerBindings"));
    std::ostringstream out;
    std::ostringstream err;

    const int exitCode = GameEngine::ComponentScanner::Run(
        {"--api-modules", Utf8Text(fs::path(GE_COMPONENT_SCANNER_FIXTURES_DIR) / "ScriptApi" / "Good"), "--emit-api",
         Utf8Text(scratch.Path() / "api"), "--emit-csharp", Utf8Text(scratch.Path() / "csharp")},
        out, err);

    EXPECT_EQ(1, exitCode);
    const std::string text = err.str();
    const std::string header =
        Utf8Text(fs::path(GE_COMPONENT_SCANNER_FIXTURES_DIR) / "ScriptApi" / "Good" / "Kinds" / "Include" / "Kinds" / "KindsScriptApi.h");
    EXPECT_EQ(text.find("the String kind"), std::string::npos) << "the generators emit text";
    EXPECT_EQ(text.find("the ColorLinear kind"), std::string::npos) << "the generators emit a linear color";
    EXPECT_NE(text.find("error: " + header + ":85: the binding generators emit a span in of numbers only (parameter `hits` holds "
                        "Record). Fix: take a span of fixed-width integers, float or double, or pass one value per call"),
              std::string::npos)
        << text;
    EXPECT_NE(text.find("error: " + header + ":126: the binding generators emit a span of results of records, entities or numbers "
                        "only (parameter `directions` holds Vec3). Fix: write the results as a marked record, as entities, or as "
                        "fixed-width integers, float or double"),
              std::string::npos)
        << text;
    EXPECT_EQ(text.find("parameter `weights`"), std::string::npos) << "the generators emit a span of floats, in and out";
    EXPECT_EQ(text.find("parameter `found`"), std::string::npos) << "the generators emit a span of records";
    EXPECT_NE(text.find("error: " + header + ":135: the binding generators emit a RenderLayerMask as a parameter or a return value "
                        "only (field `layers` of `Listener`). Fix: hold the mask's bits as a std::uint32_t field"),
              std::string::npos)
        << text;
    EXPECT_NE(text.find("the binding generators emit events with no @ge-context (`ContactBegin`)"), std::string::npos) << text;
    EXPECT_FALSE(fs::exists(scratch.Path() / "api")) << "a refused scan writes nothing";
    EXPECT_FALSE(fs::exists(scratch.Path() / "csharp"));
}

namespace
{

// One element kind of a span of numbers: its C++ spelling, its kind in the description, and the C# type a
// script passes.
struct NumberElement
{
    const char* Cpp;
    const char* Kind;
    const char* CSharp;
};

void PrintTo(const NumberElement& element, std::ostream* os)
{
    *os << element.Kind;
}

const NumberElement kNumberElements[] = {
    {"std::int8_t", "Int8", "sbyte"},     {"std::uint8_t", "UInt8", "byte"},   {"std::int16_t", "Int16", "short"},
    {"std::uint16_t", "UInt16", "ushort"}, {"std::int32_t", "Int32", "int"},   {"std::uint32_t", "UInt32", "uint"},
    {"std::int64_t", "Int64", "long"},    {"std::uint64_t", "UInt64", "ulong"}, {"float", "Float", "float"},
    {"double", "Double", "double"},
};

class ScriptNumberSpans : public testing::TestWithParam<NumberElement>
{
};

} // namespace

// A span of numbers crosses both ways for every element kind: in as the caller's elements and their length
// (a ReadOnlySpan<T> in C#, pinned for the call, also beside text), out as a span of results (a Span<T>, the
// count returned). The description, the native thunks and table, and the C# methods of one scan.
TEST_P(ScriptNumberSpans, CrossAsElementsAndALengthInAndAsResultsOut)
{
    const NumberElement& element = GetParam();
    const std::string cpp = element.Cpp;
    const std::string cs = element.CSharp;
    GameEngine::TestUtils::ScopedTempDir scratch(GameEngine::TestUtils::MakeUniqueTempDirectory("ComponentScannerNumberSpans"));
    const fs::path include = scratch.Path() / "Modules" / "Numbers" / "Include" / "Numbers";
    fs::create_directories(include);
    std::ofstream(include / "NumbersScriptApi.h", std::ios::binary)
        << "#pragma once\n\n#include <cstdint>\n#include <span>\n#include <string_view>\n\n"
           "namespace GameEngine::Numbers::Script\n{\n\n"
           "/// Keeps the values.\n// @ge-script\nvoid Keep(std::span<const " << cpp << "> values);\n\n"
           "/// Writes the values; the number there are.\n// @ge-script\nstd::int32_t List(std::span<" << cpp << "> values);\n\n"
           "/// Keeps the values under a name.\n// @ge-script\nvoid Tag(std::string_view name, std::span<const " << cpp
        << "> values);\n\n} // namespace GameEngine::Numbers::Script\n";
    const fs::path native = scratch.Path() / "native";
    const fs::path csharp = scratch.Path() / "csharp";
    std::ostringstream out;
    std::ostringstream err;

    const int exitCode = GameEngine::ComponentScanner::Run(
        {"--api-modules", Utf8Text(scratch.Path() / "Modules"), "--emit-api", Utf8Text(scratch.Path() / "api"), "--emit-native",
         Utf8Text(native), "--emit-csharp", Utf8Text(csharp)},
        out, err);

    ASSERT_EQ(0, exitCode) << err.str();
    const std::string json = ReadFile(scratch.Path() / "api" / "Numbers.json");
    const std::string spanJson = "\"name\": \"values\",\n          \"kind\": \"Span\",\n"
                                 "          \"element\": {\n            \"kind\": \"" +
                                 std::string(element.Kind) + "\"\n          }";
    EXPECT_NE(json.find(spanJson + "\n        }"), std::string::npos) << "a span in is no out parameter\n" << json;
    EXPECT_NE(json.find(spanJson + ",\n          \"out\": true"), std::string::npos) << json;

    const std::string header = ReadFile(native / "Numbers.script.gen.h");
    EXPECT_NE(header.find("GE_Result(GE_CDECL* Keep)(const " + cpp + "*, std::int32_t);"), std::string::npos) << header;
    EXPECT_NE(header.find("GE_Result(GE_CDECL* List)(" + cpp + "*, std::int32_t, std::int32_t*);"), std::string::npos) << header;
    EXPECT_NE(header.find("GE_Result(GE_CDECL* Tag)(const char*, std::int32_t, const " + cpp + "*, std::int32_t);"),
              std::string::npos)
        << header;
    EXPECT_NE(header.find("// A span in is the caller's elements and their number"), std::string::npos) << header;
    EXPECT_NE(header.find("// A span of results is the caller's buffer"), std::string::npos) << header;

    const std::string source = ReadFile(native / "Numbers.script.gen.cpp");
    EXPECT_NE(source.find("GE_Result GE_CDECL KeepThunk(const " + cpp + "* values, std::int32_t valuesLength)\n{\n"
                          "    constexpr const char* kFunction = \"Numbers.Keep\";\n"
                          "    if (values == nullptr && valuesLength != 0)\n"
                          "        return ::GameEngine::ScriptingAbi::RefuseNull(kFunction, \"values\");\n"
                          "    if (valuesLength < 0)\n"
                          "        return ::GameEngine::ScriptingAbi::RefuseNegativeLength(kFunction, \"valuesLength\");\n"),
              std::string::npos)
        << source;
    EXPECT_NE(source.find("::GameEngine::Numbers::Script::Keep(std::span<const " + cpp +
                          ">(values, static_cast<std::size_t>(valuesLength)));"),
              std::string::npos)
        << source;
    EXPECT_NE(source.find("GE_Result GE_CDECL ListThunk(" + cpp + "* values, std::int32_t valuesCapacity, std::int32_t* outResult)\n{\n"
                          "    constexpr const char* kFunction = \"Numbers.List\";\n"
                          "    if (valuesCapacity < 0)\n"
                          "        return ::GameEngine::ScriptingAbi::RefuseNegativeLength(kFunction, \"valuesCapacity\");\n"
                          "    if (values == nullptr && valuesCapacity != 0)\n"
                          "        return ::GameEngine::ScriptingAbi::RefuseNull(kFunction, \"values\");\n"
                          "    if (outResult == nullptr)\n"
                          "        return ::GameEngine::ScriptingAbi::RefuseNull(kFunction, \"outResult\");\n"),
              std::string::npos)
        << source;
    EXPECT_NE(source.find("*outResult = ::GameEngine::Numbers::Script::List(std::span<" + cpp +
                          ">(values, static_cast<std::size_t>(valuesCapacity)));"),
              std::string::npos)
        << source;
    EXPECT_NE(source.find("EMSCRIPTEN_KEEPALIVE GE_Result ge_numbers_keep(const " + cpp + "* values, std::int32_t valuesLength)"),
              std::string::npos)
        << "a span in is a pointer and a length on the web too\n" << source;

    const std::string cSharp = ReadFile(csharp / "Numbers.g.cs");
    EXPECT_NE(cSharp.find("delegate* unmanaged[Cdecl]<" + cs + "*, int, int> s_Keep"), std::string::npos) << cSharp;
    EXPECT_NE(cSharp.find("delegate* unmanaged[Cdecl]<" + cs + "*, int, int*, int> s_List"), std::string::npos) << cSharp;
    EXPECT_NE(cSharp.find("public static void Keep(ReadOnlySpan<" + cs + "> values)\n        {\n            int code;\n"
                          "            fixed (" + cs + "* valuesPointer = values)\n"
                          "                code = s_Keep(valuesPointer, values.Length);\n"),
              std::string::npos)
        << cSharp;
    EXPECT_NE(cSharp.find("public static int List(Span<" + cs + "> values)\n        {\n            int result = default;\n"
                          "            int code;\n            fixed (" + cs + "* valuesPointer = values)\n"
                          "                code = s_List(valuesPointer, values.Length, &result);\n"),
              std::string::npos)
        << cSharp;
    EXPECT_NE(cSharp.find("public static void Tag(string name, ReadOnlySpan<" + cs + "> values)"), std::string::npos) << cSharp;
    EXPECT_NE(cSharp.find("                fixed (byte* namePointer = nameUtf8.Bytes)\n"
                          "                fixed (" + cs + "* valuesPointer = values)\n"
                          "                    code = s_Tag(namePointer, nameUtf8.Bytes.Length, valuesPointer, values.Length);\n"),
              std::string::npos)
        << "a span in beside text is pinned with the text\n" << cSharp;
}

INSTANTIATE_TEST_SUITE_P(Elements, ScriptNumberSpans, testing::ValuesIn(kNumberElements),
                         [](const testing::TestParamInfo<NumberElement>& info) { return std::string(info.param.Kind); });
