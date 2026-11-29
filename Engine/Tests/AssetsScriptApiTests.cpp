// The Assets script API through its generated table, the calls a C# script makes
// (Managed/Scripting.Bindings/Generated/Assets.g.cs), on a headless engine: a project asset is found by its path, a
// mounted folder's files are found as "alias:path" (a file that arrives after the mount too, on the spot), the ids
// are the registry's, and paths that leave a folder or name no source, and mounts that cannot be served, are refused.
#include "AssetCore/GUID.h"
#include "Assets/AssetManager.h"
#include "Assets/AssetRegistry.h"
#include "Core/Application.h"
#include "Core/Engine.h"
#include "Engine/Hosting/RuntimeHost.h"
#include "Scripting/ScriptingABI.h"
#include "Scripting/ScriptsConfig.h"
#include "Types/PathUtils.h"
#include "scripting/Assets.script.gen.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

using namespace GameEngine;
namespace fs = std::filesystem;

namespace
{
class AssetsApplication final : public Application
{
  public:
    using Application::Application;
};

const GE_Assets_Table_v1& Table()
{
    const void* table = nullptr;
    uint32_t size = 0;
    EXPECT_EQ(GE_Assets_GetInterface(GE_Assets_Hash, &table, &size), GE_Result_Ok);
    EXPECT_EQ(size, sizeof(GE_Assets_Table_v1));
    return *static_cast<const GE_Assets_Table_v1*>(table);
}

bool ScriptMount(std::string_view alias, const fs::path& folder)
{
    const std::string text = PathToUtf8(folder);
    uint8_t mounted = 0;
    EXPECT_EQ(Table().Mount(alias.data(), static_cast<int32_t>(alias.size()), text.data(), static_cast<int32_t>(text.size()),
                            &mounted),
              GE_Result_Ok);
    return mounted != 0;
}

std::string ScriptFind(std::string_view path)
{
    char text[128] = {};
    int32_t length = 0;
    EXPECT_EQ(Table().Find(path.data(), static_cast<int32_t>(path.size()), text, static_cast<int32_t>(sizeof(text)), &length),
              GE_Result_Ok);
    EXPECT_LE(length, static_cast<int32_t>(sizeof(text)));
    return std::string(text, static_cast<std::size_t>(length));
}

void WriteFile(const fs::path& path, std::string_view content)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
}

class AssetsScriptApiTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        m_PreviousCwd = fs::current_path();
        m_Root = fs::temp_directory_path() / ("assets-script-" + GUID::Generate().ToString());
        WriteFile(m_Root / "Assets/Textures/spark.txt", "spark");
        m_Downloads = m_Root / "Downloads";
        WriteFile(m_Downloads / "job_1/hearts.txt", "hearts");
        fs::create_directories(m_Root / "Elsewhere");
        ScriptsConfig scripts{};
        scripts.disableClr = true;
        scripts.enableHotReload = false;
        scripts.enableAsyncHotReload = false;
        scripts.enableAutoProjectGeneration = false;
        EngineCore::GetInstance().SetScriptsConfig(scripts);
        ApplicationConfig config{};
        config.Name = "AssetsScriptApiTest";
        config.WorkspaceDirectory = m_Root.string();
        config.AssetDirectory = "Assets";
        config.Headless = true;
        m_Application = std::make_unique<AssetsApplication>(config);
        ASSERT_TRUE(m_Application->Initialize());
        m_Host = std::make_unique<RuntimeHost>(*m_Application, RuntimeHostDesc{}, RuntimeHostHooks{});
        ASSERT_TRUE(m_Host->InitWindow());
        ASSERT_TRUE(m_Host->InitRendering());
    }

    void TearDown() override
    {
        if (m_Host)
            m_Host->Shutdown();
        m_Host.reset();
        if (m_Application)
            m_Application->Shutdown();
        m_Application.reset();
        std::error_code ec;
        fs::current_path(m_PreviousCwd, ec);
        fs::remove_all(m_Root, ec);
    }

    static AssetRegistry& Registry() { return EngineCore::GetInstance().GetAssetManager().GetRegistry(); }

    fs::path m_PreviousCwd;
    fs::path m_Root;
    fs::path m_Downloads;
    std::unique_ptr<AssetsApplication> m_Application;
    std::unique_ptr<RuntimeHost> m_Host;
};
} // namespace

TEST_F(AssetsScriptApiTest, AProjectAssetIsFoundByItsPathWithTheRegistrysId)
{
    const std::string id = ScriptFind("Textures/spark.txt");
    ASSERT_FALSE(id.empty());
    const GUID registered = Registry().GetAssetGUID(EngineCore::GetInstance().GetResolvedAssetRoot() / "Textures/spark.txt");
    ASSERT_FALSE(registered.IsNull());
    EXPECT_EQ(id, registered.ToString());
    EXPECT_EQ(id.size(), 36u) << "8-4-4-4-12 hex digits";
}

TEST_F(AssetsScriptApiTest, AMountedFoldersFilesAreFoundAsAliasPathAndNewFilesOnTheSpot)
{
    EXPECT_EQ(ScriptFind("downloads:job_1/hearts.txt"), "") << "nothing is mounted yet";
    ASSERT_TRUE(ScriptMount("Downloads", m_Downloads));

    const std::string hearts = ScriptFind("downloads:job_1/hearts.txt");
    ASSERT_FALSE(hearts.empty());
    EXPECT_EQ(hearts, Registry().ResolveByAlias("downloads:job_1/hearts.txt").ToString());
    EXPECT_EQ(ScriptFind("DOWNLOADS:job_1/hearts.txt"), hearts) << "an alias is not case-sensitive";

    // A file that arrives after the mount is found at once, before any watcher has seen it.
    WriteFile(m_Downloads / "job_2/stars.txt", "stars");
    const std::string stars = ScriptFind("downloads:job_2/stars.txt");
    ASSERT_FALSE(stars.empty());
    EXPECT_NE(stars, hearts);
    EXPECT_EQ(ScriptFind("downloads:job_2/stars.txt"), stars) << "the same file keeps its id";
    EXPECT_EQ(ScriptFind("downloads:job_2/missing.txt"), "");
}

TEST_F(AssetsScriptApiTest, PathsThatLeaveAFolderOrNameNoSourceFindNothing)
{
    ASSERT_TRUE(ScriptMount("downloads", m_Downloads));
    WriteFile(m_Root / "secret.txt", "secret");
    EXPECT_EQ(ScriptFind("../secret.txt"), "");
    EXPECT_EQ(ScriptFind("downloads:../secret.txt"), "");
    EXPECT_EQ(ScriptFind("downloads:job_1/../../secret.txt"), "");
    // An escape that lands in another source would find that source's asset: each is refused all the same.
    ASSERT_FALSE(ScriptFind("Textures/spark.txt").empty());
    ASSERT_FALSE(ScriptFind("downloads:job_1/hearts.txt").empty());
    EXPECT_EQ(ScriptFind("downloads:../Assets/Textures/spark.txt"), "") << "from a mounted folder into the project";
    EXPECT_EQ(ScriptFind("../Downloads/job_1/hearts.txt"), "") << "from the project into a mounted folder";
    EXPECT_EQ(ScriptFind(PathToUtf8(m_Root / "secret.txt")), "") << "absolute paths are refused";
    EXPECT_EQ(ScriptFind("nosuch:job_1/hearts.txt"), "");
    EXPECT_EQ(ScriptFind("bad alias:job_1/hearts.txt"), "");
    EXPECT_EQ(ScriptFind(""), "");
    EXPECT_EQ(ScriptFind("downloads:"), "");
}

TEST_F(AssetsScriptApiTest, AMountThatCannotBeServedIsRefusedAndTheSameMountAgainIsAccepted)
{
    EXPECT_FALSE(ScriptMount("downloads", fs::path("Downloads"))) << "a relative folder";
    EXPECT_FALSE(ScriptMount("downloads", m_Root / "Missing")) << "a folder that does not exist";
    EXPECT_FALSE(ScriptMount("bad alias", m_Downloads)) << "an alias with a space";
    EXPECT_FALSE(ScriptMount("", m_Downloads));

    ASSERT_TRUE(ScriptMount("downloads", m_Downloads));
    EXPECT_TRUE(ScriptMount("downloads", m_Downloads)) << "the same folder under the same alias";
    EXPECT_FALSE(ScriptMount("downloads", m_Root / "Elsewhere")) << "the alias names another folder";
    EXPECT_FALSE(ScriptMount("again", m_Downloads)) << "a folder already mounted";
    EXPECT_FALSE(ScriptMount("inside", m_Downloads / "job_1")) << "a folder inside a mounted one";
    EXPECT_FALSE(ScriptMount("project", m_Root / "Elsewhere")) << "the project's own alias";
}
