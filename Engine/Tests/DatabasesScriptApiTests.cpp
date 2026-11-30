// The Databases script API through its generated table, the calls a C# script makes
// (Managed/Scripting.Bindings/Generated/Databases.g.cs), on a headless engine: a database file is created with its
// folder, statements take JSON parameters and give their rows as JSON, full-text search (FTS5) is there, a script of
// statements runs in order, rows outlive the connection, refused calls say why, a failed script leaves no transaction
// open, and closing forgets the database's results.
#include "AssetCore/GUID.h"
#include "Core/Application.h"
#include "Core/Engine.h"
#include "Scripting/ScriptingABI.h"
#include "Scripting/ScriptsConfig.h"

#include "scripting/Databases.script.gen.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

using namespace GameEngine;
namespace fs = std::filesystem;

namespace
{

const GE_Databases_Table_v1& Table()
{
    const void* table = nullptr;
    uint32_t size = 0;
    EXPECT_EQ(GE_Databases_GetInterface(GE_Databases_Hash, &table, &size), GE_Result_Ok);
    EXPECT_EQ(size, sizeof(GE_Databases_Table_v1));
    return *static_cast<const GE_Databases_Table_v1*>(table);
}

std::string LastError()
{
    char text[1024] = {};
    int32_t length = 0;
    EXPECT_EQ(GE_GetLastScriptError(text, static_cast<int32_t>(sizeof(text)), &length), GE_Result_Ok);
    return std::string(text, static_cast<std::size_t>(std::min<int32_t>(length, sizeof(text))));
}

// Opens a database; 0 when it was refused.
uint64_t Open(const fs::path& path)
{
    const std::string text = path.string();
    uint64_t id = 0;
    if (Table().OpenDatabase(text.data(), static_cast<int32_t>(text.size()), &id) != GE_Result_Ok)
        return 0;
    return id;
}

std::string ResultOf(uint64_t result)
{
    std::string text(256, '\0');
    int32_t length = 0;
    EXPECT_EQ(Table().ResultText(result, text.data(), static_cast<int32_t>(text.size()), &length), GE_Result_Ok);
    if (length > static_cast<int32_t>(text.size()))
    {
        text.resize(static_cast<std::size_t>(length));
        EXPECT_EQ(Table().ResultText(result, text.data(), length, &length), GE_Result_Ok);
    }
    text.resize(static_cast<std::size_t>(length));
    return text;
}

// Runs SQL and gives its result's JSON, or "refused: <why>".
std::string Exec(uint64_t database, std::string_view sql, std::string_view parameters = {})
{
    uint64_t result = 0;
    if (Table().Run(database, sql.data(), static_cast<int32_t>(sql.size()), parameters.data(),
                    static_cast<int32_t>(parameters.size()), &result) != GE_Result_Ok)
        return "refused: " + LastError();
    std::string text = ResultOf(result);
    EXPECT_EQ(Table().ReleaseResult(result), GE_Result_Ok);
    return text;
}

class DatabasesScriptApiTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        m_PreviousCwd = fs::current_path();
        m_Root = fs::temp_directory_path() / ("databases-" + GUID::Generate().ToString());
        fs::create_directories(m_Root / "Assets");
        ScriptsConfig scripts{};
        scripts.disableClr = true;
        scripts.enableHotReload = false;
        scripts.enableAsyncHotReload = false;
        scripts.enableAutoProjectGeneration = false;
        EngineCore::GetInstance().SetScriptsConfig(scripts);
        ApplicationConfig config{};
        config.Name = "DatabasesScriptApiTest";
        config.WorkspaceDirectory = m_Root.string();
        config.AssetDirectory = "Assets";
        config.Headless = true;
        ASSERT_TRUE(EngineCore::GetInstance().Initialize(config));
    }

    void TearDown() override
    {
        EngineCore::GetInstance().Shutdown();
        std::error_code ec;
        fs::current_path(m_PreviousCwd, ec);
        fs::remove_all(m_Root, ec);
    }

    fs::path m_PreviousCwd;
    fs::path m_Root;
};

} // namespace

TEST_F(DatabasesScriptApiTest, StatementsTakeJsonParametersAndGiveTheirRowsAsJson)
{
    const uint64_t db = Open(m_Root / "data" / "diary.db");
    ASSERT_NE(db, 0u) << LastError();
    EXPECT_TRUE(fs::exists(m_Root / "data" / "diary.db")) << "the file and its folder are created";

    EXPECT_EQ(Exec(db, "CREATE TABLE tasks (id INTEGER PRIMARY KEY, what TEXT, due REAL, done INTEGER, note TEXT)"),
              R"({"changes":0,"lastInsertId":0})");
    EXPECT_EQ(Exec(db, "INSERT INTO tasks (what, due, done, note) VALUES (?, ?, ?, ?)", R"(["call the dentist", 15.5, false, null])"),
              R"({"changes":1,"lastInsertId":1})");
    EXPECT_EQ(Exec(db, "INSERT INTO tasks (what, due, done) VALUES (?1, ?2, ?3)", R"(["send Sam the deck", 9, true])"),
              R"({"changes":1,"lastInsertId":2})");
    EXPECT_EQ(Exec(db, "SELECT what, due, done, note FROM tasks ORDER BY id"),
              R"({"changes":1,"lastInsertId":2,"rows":[{"done":0,"due":15.5,"note":null,"what":"call the dentist"},)"
              R"({"done":1,"due":9.0,"note":null,"what":"send Sam the deck"}]})");
    EXPECT_EQ(Exec(db, "SELECT count(*) AS n FROM tasks WHERE done = ?", "[1]"), R"({"changes":1,"lastInsertId":2,"rows":[{"n":1}]})");
    EXPECT_EQ(Exec(db, "SELECT what FROM tasks WHERE what = 'nothing'"), R"({"changes":1,"lastInsertId":2,"rows":[]})");
    EXPECT_EQ(Table().CloseDatabase(db), GE_Result_Ok);
}

TEST_F(DatabasesScriptApiTest, FullTextSearchFindsWords)
{
    const uint64_t db = Open(m_Root / "notes.db");
    ASSERT_NE(db, 0u) << LastError();
    // FTS5 keeps its own rows (its shadow tables), so the counts after it are its own: only the outcome is checked.
    EXPECT_EQ(Exec(db, "CREATE VIRTUAL TABLE notes USING fts5(body)").find("refused"), std::string::npos);
    Exec(db, "INSERT INTO notes (body) VALUES (?), (?)", R"(["the budget meeting moved to Friday", "buy cat food"])");
    EXPECT_NE(Exec(db, "SELECT body FROM notes WHERE notes MATCH ?", R"(["budget"])")
                  .find(R"("rows":[{"body":"the budget meeting moved to Friday"}])"),
              std::string::npos);
    Table().CloseDatabase(db);
}

TEST_F(DatabasesScriptApiTest, AScriptRunsInOrderAndItsResultIsTheLastStatements)
{
    const uint64_t db = Open(m_Root / "script.db");
    ASSERT_NE(db, 0u) << LastError();
    EXPECT_EQ(Exec(db, "CREATE TABLE t (x); INSERT INTO t VALUES (1); INSERT INTO t VALUES (2);\n"
                      "-- a comment between statements\nSELECT sum(x) AS total FROM t;"),
              R"({"changes":1,"lastInsertId":2,"rows":[{"total":3}]})");
    Table().CloseDatabase(db);
}

TEST_F(DatabasesScriptApiTest, RowsOutliveTheConnectionAndClosingForgetsResults)
{
    const fs::path file = m_Root / "keep.db";
    uint64_t db = Open(file);
    ASSERT_NE(db, 0u) << LastError();
    Exec(db, "CREATE TABLE facts (fact TEXT)");
    Exec(db, "INSERT INTO facts VALUES (?)", R"(["likes tea"])");
    uint64_t kept = 0;
    const std::string_view select = "SELECT fact FROM facts";
    ASSERT_EQ(Table().Run(db, select.data(), static_cast<int32_t>(select.size()), nullptr, 0, &kept), GE_Result_Ok);
    EXPECT_NE(ResultOf(kept), "");
    EXPECT_EQ(Table().CloseDatabase(db), GE_Result_Ok);
    EXPECT_EQ(ResultOf(kept), "") << "closing forgets the database's results";

    db = Open(file);
    ASSERT_NE(db, 0u) << LastError();
    EXPECT_EQ(Exec(db, "SELECT fact FROM facts"), R"({"changes":0,"lastInsertId":0,"rows":[{"fact":"likes tea"}]})");
    Table().CloseDatabase(db);
}

TEST_F(DatabasesScriptApiTest, RefusedCallsSayWhyAndAFailedScriptLeavesNoTransactionOpen)
{
    EXPECT_NE(Exec(4242, "SELECT 1").find("no database has the id 4242"), std::string::npos) << Exec(4242, "SELECT 1");
    EXPECT_EQ(Open(""), 0u);

    const uint64_t db = Open(m_Root / "refusals.db");
    ASSERT_NE(db, 0u) << LastError();
    EXPECT_NE(Exec(db, "SELEC 1").find("syntax error"), std::string::npos) << Exec(db, "SELEC 1");
    EXPECT_NE(Exec(db, "SELECT ?", R"([{"an": "object"}])").find("JSON array"), std::string::npos);
    EXPECT_NE(Exec(db, "SELECT ?", "not json").find("JSON array"), std::string::npos);

    Exec(db, "CREATE TABLE t (x UNIQUE)");
    EXPECT_NE(Exec(db, "BEGIN; INSERT INTO t VALUES (1); INSERT INTO t VALUES (1); COMMIT;").find("UNIQUE"), std::string::npos);
    EXPECT_NE(Exec(db, "SELECT count(*) AS n FROM t").find(R"("rows":[{"n":0}])"), std::string::npos)
        << "the failed transaction was rolled back";
    EXPECT_EQ(Exec(db, "BEGIN; INSERT INTO t VALUES (2); COMMIT;").find("refused"), std::string::npos)
        << "no transaction was left open";
    Table().CloseDatabase(db);
    EXPECT_EQ(Table().CloseDatabase(db), GE_Result_Ok) << "closing an id that is not open does nothing";
}

TEST_F(DatabasesScriptApiTest, AFileThatIsNotADatabaseIsRefused)
{
    const fs::path file = m_Root / "notes.txt";
    std::ofstream(file) << "these are not the bytes of a database, they are a long enough line of plain text";
    EXPECT_EQ(Open(file), 0u);
    EXPECT_NE(LastError().find("cannot be opened"), std::string::npos) << LastError();
}
