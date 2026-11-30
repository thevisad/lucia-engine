#pragma once

// The Databases script API: SQLite database files for a game's scripts (docs/scripting/databases.mdx): a save, a
// journal, an app's own records, with full-text search (FTS5). Every marked declaration is generated into the C#
// binding (Databases); a native script calls the same functions. Every call may be made from any thread; one database
// runs one statement at a time. The bodies are in this module (Source/DatabasesScriptApi.cpp).

#include <cstdint>
#include <string>
#include <string_view>

namespace GameEngine::Database
{

/// Opens the SQLite database file at `path`, creating it and its folder when they do not exist, and returns its id. The
/// file is written ahead in a journal (WAL), foreign keys are enforced, and a statement that finds the file busy waits
/// for up to 2 seconds. A path that is empty, or a file that cannot be opened or is not a database, is refused.
// @ge-script @ge-any-thread
std::uint64_t OpenDatabase(std::string_view path);

/// Closes the database, and forgets the results of its statements. An id that is not open is left alone.
// @ge-script @ge-any-thread
void CloseDatabase(std::uint64_t database);

/// Runs SQL on the database and returns the id of its result, which ResultText reads. `parameters` is a JSON array of
/// null, true or false, numbers and strings, bound in order to the statement's parameters (?, ?1, :name); empty binds
/// nothing. SQL of several statements (a schema) runs them in order, binding the parameters to each that has any; the
/// result is the last one's. The result is a JSON object: "rows", an array of objects of column name to value (an
/// integer or a real number, a string, null, or a blob as base64), for a statement that returns rows; "changes", the
/// rows the last statement inserted, changed or deleted; and "lastInsertId". A database id that is not open, parameters
/// that are not such an array, and SQL that does not compile or fails are refused with SQLite's message. Each statement
/// is atomic, so one that failed changed nothing; the statements of a script before it stand, unless the script is one
/// transaction (BEGIN ... COMMIT).
// @ge-script @ge-any-thread
std::uint64_t Run(std::uint64_t database, std::string_view sql, std::string_view parameters);

/// The JSON of a result that Run returned, or empty for an id that is not one. Reading it does not release it.
// @ge-script @ge-any-thread
std::string ResultText(std::uint64_t resultId);

/// Forgets a result. An id that is not one is left alone.
// @ge-script @ge-any-thread
void ReleaseResult(std::uint64_t resultId);

} // namespace GameEngine::Database
