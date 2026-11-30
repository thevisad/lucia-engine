cmake_minimum_required(VERSION 3.20)
project(Database LANGUAGES CXX)

# SQLite database files for the engine and its scripts: docs/scripting/databases.mdx. SQLite comes from the sqlite3
# vcpkg port, built with full-text search (the fts5 feature, vcpkg.json).
file(GLOB_RECURSE DATABASE_PUBLIC_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/Include/Database/*.h)

add_library(Database OBJECT ${DATABASE_PUBLIC_HEADERS} Source/DatabasesScriptApi.cpp)

set_target_properties(Database PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    FOLDER "Database"
)
target_compile_features(Database PUBLIC cxx_std_20)

target_include_directories(Database
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/Include
    PRIVATE
        Source
)

target_link_libraries(Database PUBLIC Types)

find_package(SQLite3 REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
target_link_libraries(Database PRIVATE SQLite::SQLite3 nlohmann_json::nlohmann_json)
