#include "Database/DatabasesScriptApi.h"

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace GameEngine::Database
{
namespace
{

// One open database: its connection, and the lock that lets one statement run on it at a time.
struct OpenDb
{
    sqlite3* Connection = nullptr;
    std::mutex Lock;
    ~OpenDb()
    {
        if (Connection)
            sqlite3_close_v2(Connection);
    }
};

// The open databases and the results of their statements, by id. A result remembers its database, so closing the
// database forgets them.
struct Registry
{
    std::mutex Lock;
    std::uint64_t NextId = 1;
    std::unordered_map<std::uint64_t, std::shared_ptr<OpenDb>> Databases;
    std::unordered_map<std::uint64_t, std::pair<std::uint64_t, std::string>> Results;
};

Registry& TheRegistry()
{
    static Registry registry;
    return registry;
}

std::string Base64(const unsigned char* bytes, int size)
{
    static constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    text.reserve(static_cast<std::size_t>((size + 2) / 3 * 4));
    for (int i = 0; i < size; i += 3)
    {
        const unsigned value = static_cast<unsigned>(bytes[i]) << 16 |
                               (i + 1 < size ? static_cast<unsigned>(bytes[i + 1]) << 8 : 0u) |
                               (i + 2 < size ? static_cast<unsigned>(bytes[i + 2]) : 0u);
        text += kDigits[value >> 18 & 63];
        text += kDigits[value >> 12 & 63];
        text += i + 1 < size ? kDigits[value >> 6 & 63] : '=';
        text += i + 2 < size ? kDigits[value & 63] : '=';
    }
    return text;
}

// Binds the parameters to the statement, in order, as far as it has parameters.
void Bind(sqlite3_stmt* statement, const nlohmann::json& parameters)
{
    const int count = sqlite3_bind_parameter_count(statement);
    for (int index = 0; index < count && index < static_cast<int>(parameters.size()); ++index)
    {
        const nlohmann::json& value = parameters[static_cast<std::size_t>(index)];
        const int slot = index + 1;
        int code = SQLITE_OK;
        if (value.is_null())
            code = sqlite3_bind_null(statement, slot);
        else if (value.is_boolean())
            code = sqlite3_bind_int(statement, slot, value.get<bool>() ? 1 : 0);
        else if (value.is_number_integer())
            code = sqlite3_bind_int64(statement, slot, value.get<std::int64_t>());
        else if (value.is_number())
            code = sqlite3_bind_double(statement, slot, value.get<double>());
        else
        {
            const std::string text = value.get<std::string>();
            code = sqlite3_bind_text(statement, slot, text.data(), static_cast<int>(text.size()), SQLITE_TRANSIENT);
        }
        if (code != SQLITE_OK)
            throw std::runtime_error(std::format("parameter {} cannot be bound: {}", slot, sqlite3_errstr(code)));
    }
}

nlohmann::json Column(sqlite3_stmt* statement, int column)
{
    switch (sqlite3_column_type(statement, column))
    {
    case SQLITE_INTEGER:
        return sqlite3_column_int64(statement, column);
    case SQLITE_FLOAT:
        return sqlite3_column_double(statement, column);
    case SQLITE_TEXT:
        return std::string(reinterpret_cast<const char*>(sqlite3_column_text(statement, column)),
                           static_cast<std::size_t>(sqlite3_column_bytes(statement, column)));
    case SQLITE_BLOB:
        return Base64(static_cast<const unsigned char*>(sqlite3_column_blob(statement, column)),
                      sqlite3_column_bytes(statement, column));
    default:
        return nullptr;
    }
}

} // namespace

std::uint64_t OpenDatabase(std::string_view path)
{
    if (path.empty())
        throw std::invalid_argument("a database needs a path");
    const std::filesystem::path file{std::u8string(path.begin(), path.end())};
    std::error_code ignored;
    if (file.has_parent_path())
        std::filesystem::create_directories(file.parent_path(), ignored);

    auto database = std::make_shared<OpenDb>();
    const std::string name(path);
    const int code = sqlite3_open_v2(name.c_str(), &database->Connection,
                                     SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (code != SQLITE_OK)
    {
        const std::string why = database->Connection ? sqlite3_errmsg(database->Connection) : sqlite3_errstr(code);
        throw std::runtime_error(std::format("{} cannot be opened: {}", name, why));
    }
    sqlite3_busy_timeout(database->Connection, 2000);
    char* error = nullptr;
    // A file that is not a database fails here, at its first read.
    if (sqlite3_exec(database->Connection, "PRAGMA journal_mode=WAL; PRAGMA foreign_keys=ON;", nullptr, nullptr, &error) !=
        SQLITE_OK)
    {
        const std::string why = error ? error : "unknown error";
        sqlite3_free(error);
        throw std::runtime_error(std::format("{} cannot be opened: {}", name, why));
    }

    Registry& registry = TheRegistry();
    std::lock_guard lock(registry.Lock);
    const std::uint64_t id = registry.NextId++;
    registry.Databases.emplace(id, std::move(database));
    return id;
}

void CloseDatabase(std::uint64_t database)
{
    Registry& registry = TheRegistry();
    std::shared_ptr<OpenDb> closing;
    {
        std::lock_guard lock(registry.Lock);
        auto found = registry.Databases.find(database);
        if (found == registry.Databases.end())
            return;
        closing = std::move(found->second);
        registry.Databases.erase(found);
        std::erase_if(registry.Results, [&](const auto& result) { return result.second.first == database; });
    }
    // A statement running on another thread finishes first; the connection closes when the last holder lets go.
    std::lock_guard running(closing->Lock);
}

std::uint64_t Run(std::uint64_t database, std::string_view sql, std::string_view parameters)
{
    Registry& registry = TheRegistry();
    std::shared_ptr<OpenDb> open;
    {
        std::lock_guard lock(registry.Lock);
        auto found = registry.Databases.find(database);
        if (found == registry.Databases.end())
            throw std::invalid_argument(std::format("no database has the id {}", database));
        open = found->second;
    }

    nlohmann::json bound = nlohmann::json::array();
    if (!parameters.empty())
    {
        bound = nlohmann::json::parse(parameters, nullptr, /*allow_exceptions=*/false);
        if (!bound.is_array() || std::any_of(bound.begin(), bound.end(), [](const nlohmann::json& value) {
                return !(value.is_null() || value.is_boolean() || value.is_number() || value.is_string());
            }))
            throw std::invalid_argument("parameters must be a JSON array of null, booleans, numbers and strings");
    }

    std::lock_guard running(open->Lock);
    sqlite3* connection = open->Connection;
    nlohmann::json rows = nlohmann::json::array();
    bool returnedRows = false;
    const std::string text(sql);
    const char* next = text.c_str();
    const char* end = text.c_str() + text.size();
    // A script that began a transaction and then failed leaves none open: Run rolls back what it began.
    const bool wasAutocommit = sqlite3_get_autocommit(connection) != 0;
    auto fail = [&](const std::string& why) {
        if (wasAutocommit && sqlite3_get_autocommit(connection) == 0)
            sqlite3_exec(connection, "ROLLBACK", nullptr, nullptr, nullptr);
        throw std::runtime_error(why);
    };
    while (next < end)
    {
        sqlite3_stmt* statement = nullptr;
        const char* tail = nullptr;
        if (sqlite3_prepare_v2(connection, next, static_cast<int>(end - next), &statement, &tail) != SQLITE_OK)
            fail(sqlite3_errmsg(connection));
        next = tail;
        if (!statement)
            continue; // only white space or a comment was left
        std::unique_ptr<sqlite3_stmt, int (*)(sqlite3_stmt*)> owned(statement, sqlite3_finalize);
        try
        {
            Bind(statement, bound);
        }
        catch (const std::exception& error)
        {
            fail(error.what());
        }
        const int columns = sqlite3_column_count(statement);
        if (columns > 0)
        {
            rows = nlohmann::json::array();
            returnedRows = true;
        }
        for (;;)
        {
            const int code = sqlite3_step(statement);
            if (code == SQLITE_DONE)
                break;
            if (code != SQLITE_ROW)
                fail(sqlite3_errmsg(connection));
            nlohmann::json row = nlohmann::json::object();
            for (int column = 0; column < columns; ++column)
                row[sqlite3_column_name(statement, column)] = Column(statement, column);
            rows.push_back(std::move(row));
        }
    }

    nlohmann::json result = nlohmann::json::object();
    if (returnedRows)
        result["rows"] = std::move(rows);
    result["changes"] = sqlite3_changes(connection);
    result["lastInsertId"] = static_cast<std::int64_t>(sqlite3_last_insert_rowid(connection));

    std::lock_guard lock(registry.Lock);
    const std::uint64_t id = registry.NextId++;
    registry.Results.emplace(id, std::make_pair(database, result.dump()));
    return id;
}

std::string ResultText(std::uint64_t resultId)
{
    Registry& registry = TheRegistry();
    std::lock_guard lock(registry.Lock);
    auto found = registry.Results.find(resultId);
    return found == registry.Results.end() ? std::string() : found->second.second;
}

void ReleaseResult(std::uint64_t resultId)
{
    Registry& registry = TheRegistry();
    std::lock_guard lock(registry.Lock);
    registry.Results.erase(resultId);
}

} // namespace GameEngine::Database
