// SQLite backend of db::Connection (the only backend so far).
#include <sqlite3.h>

#include "server/db/database.h"

namespace sarac::db {
namespace {

[[noreturn]] void fail(sqlite3* db, const std::string& what) {
  throw Error(what + ": " + (db ? sqlite3_errmsg(db) : "out of memory"));
}

class SqliteStatement final : public Statement {
public:
 SqliteStatement(sqlite3* db, sqlite3_stmt* stmt) : h_(db), s_(stmt) {}
 ~SqliteStatement() override { sqlite3_finalize(s_); }

 void bind(int index, const Value& value) override {
   int rc = SQLITE_OK;
   if (std::holds_alternative<Null>(value)) rc = sqlite3_bind_null(s_, index);
   else if (auto asInteger = std::get_if<int64_t>(&value)) rc = sqlite3_bind_int64(s_, index, *asInteger);
   else if (auto asReal = std::get_if<double>(&value)) rc = sqlite3_bind_double(s_, index, *asReal);
   else if (auto asText = std::get_if<std::string>(&value))
     rc = sqlite3_bind_text(s_, index, asText->data(), static_cast<int>(asText->size()), SQLITE_TRANSIENT);
   else if (auto asBlob = std::get_if<Blob>(&value))
     rc = sqlite3_bind_blob(s_, index, asBlob->data(), static_cast<int>(asBlob->size()), SQLITE_TRANSIENT);
   if (rc != SQLITE_OK) fail(h_, "bind");
 }

  bool step() override {
    const int rc = sqlite3_step(s_);
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    fail(h_, "step");
  }

  void reset() override { sqlite3_reset(s_); }
  int columnCount() const override { return sqlite3_column_count(s_); }

  Value column(int index) const override {
    switch (sqlite3_column_type(s_, index)) {
      case SQLITE_INTEGER: return static_cast<int64_t>(sqlite3_column_int64(s_, index));
      case SQLITE_FLOAT: return sqlite3_column_double(s_, index);
      case SQLITE_TEXT: {
        auto text = reinterpret_cast<const char*>(sqlite3_column_text(s_, index));
        return std::string(text, static_cast<size_t>(sqlite3_column_bytes(s_, index)));
      }
      case SQLITE_BLOB: {
        auto bytes = static_cast<const uint8_t*>(sqlite3_column_blob(s_, index));
        return Blob(bytes, bytes + sqlite3_column_bytes(s_, index));
      }
      default: return Null{};
    }
  }

private:
  sqlite3* h_;
  sqlite3_stmt* s_;
};

class SqliteConnection final : public Connection {
public:
 explicit SqliteConnection(sqlite3* db) : h_(db) {}
 ~SqliteConnection() override { sqlite3_close_v2(h_); }

 std::string_view backend() const override { return "sqlite"; }

 void exec(std::string_view sql) override {
   char* msg = nullptr;
   if (sqlite3_exec(h_, std::string(sql).c_str(), nullptr, nullptr, &msg) != SQLITE_OK) {
     std::string message = msg ? msg : "exec";
     sqlite3_free(msg);
     throw Error("exec: " + message);
   }
  }

  std::unique_ptr<Statement> prepare(std::string_view sql) override {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(h_, sql.data(), static_cast<int>(sql.size()), &stmt, nullptr) != SQLITE_OK)
      fail(h_, "prepare '" + std::string(sql) + "'");
    return std::make_unique<SqliteStatement>(h_, stmt);
  }

  std::string typeName(ColumnType type, int length) const override {
    switch (type) {
      case ColumnType::Integer:
      case ColumnType::BigInt: return "INTEGER";
      case ColumnType::Real: return "REAL";
      case ColumnType::Text: return length > 0 ? "VARCHAR(" + std::to_string(length) + ")" : "TEXT";
      case ColumnType::Blob: return "BLOB";
    }
    return "TEXT";
  }

  void begin() override { exec("BEGIN"); }
  void commit() override { exec("COMMIT"); }
  void rollback() override { exec("ROLLBACK"); }
  int64_t changes() const override { return sqlite3_changes64(h_); }

private:
  sqlite3* h_;
};

}  // namespace

std::unique_ptr<Connection> openSqlite(const std::string& path) {
  sqlite3* db = nullptr;
  const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
  if (sqlite3_open_v2(path.c_str(), &db, flags, nullptr) != SQLITE_OK) {
    std::string message = db ? sqlite3_errmsg(db) : "out of memory";
    sqlite3_close_v2(db);
    throw Error("open '" + path + "': " + message);
  }
  sqlite3_busy_timeout(db, 5000);
  auto conn = std::make_unique<SqliteConnection>(db);
  conn->exec("PRAGMA foreign_keys = ON");
  if (path != ":memory:") conn->exec("PRAGMA journal_mode = WAL");
  return conn;
}

}  // namespace sarac::db
