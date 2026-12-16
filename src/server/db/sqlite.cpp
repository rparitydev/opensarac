// SQLite backend of db::Connection (the only backend so far).
#include <sqlite3.h>

#include "server/db/database.h"

namespace sarac::db {
namespace {

[[noreturn]] void fail(sqlite3* h, const std::string& what) {
  throw Error(what + ": " + (h ? sqlite3_errmsg(h) : "out of memory"));
}

class SqliteStatement final : public Statement {
public:
  SqliteStatement(sqlite3* h, sqlite3_stmt* s) : h_(h), s_(s) {}
  ~SqliteStatement() override { sqlite3_finalize(s_); }

  void bind(int index, const Value& v) override {
    int rc = SQLITE_OK;
    if (std::holds_alternative<Null>(v)) rc = sqlite3_bind_null(s_, index);
    else if (auto p = std::get_if<int64_t>(&v)) rc = sqlite3_bind_int64(s_, index, *p);
    else if (auto p = std::get_if<double>(&v)) rc = sqlite3_bind_double(s_, index, *p);
    else if (auto p = std::get_if<std::string>(&v))
      rc = sqlite3_bind_text(s_, index, p->data(), static_cast<int>(p->size()), SQLITE_TRANSIENT);
    else if (auto p = std::get_if<Blob>(&v))
      rc = sqlite3_bind_blob(s_, index, p->data(), static_cast<int>(p->size()), SQLITE_TRANSIENT);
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
        auto p = reinterpret_cast<const char*>(sqlite3_column_text(s_, index));
        return std::string(p, static_cast<size_t>(sqlite3_column_bytes(s_, index)));
      }
      case SQLITE_BLOB: {
        auto p = static_cast<const uint8_t*>(sqlite3_column_blob(s_, index));
        return Blob(p, p + sqlite3_column_bytes(s_, index));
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
  explicit SqliteConnection(sqlite3* h) : h_(h) {}
  ~SqliteConnection() override { sqlite3_close_v2(h_); }

  std::string_view backend() const override { return "sqlite"; }

  void exec(std::string_view sql) override {
    char* msg = nullptr;
    if (sqlite3_exec(h_, std::string(sql).c_str(), nullptr, nullptr, &msg) != SQLITE_OK) {
      std::string m = msg ? msg : "exec";
      sqlite3_free(msg);
      throw Error("exec: " + m);
    }
  }

  std::unique_ptr<Statement> prepare(std::string_view sql) override {
    sqlite3_stmt* s = nullptr;
    if (sqlite3_prepare_v2(h_, sql.data(), static_cast<int>(sql.size()), &s, nullptr) != SQLITE_OK)
      fail(h_, "prepare '" + std::string(sql) + "'");
    return std::make_unique<SqliteStatement>(h_, s);
  }

  std::string typeName(ColumnType t, int length) const override {
    switch (t) {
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
  sqlite3* h = nullptr;
  const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
  if (sqlite3_open_v2(path.c_str(), &h, flags, nullptr) != SQLITE_OK) {
    std::string m = h ? sqlite3_errmsg(h) : "out of memory";
    sqlite3_close_v2(h);
    throw Error("open '" + path + "': " + m);
  }
  sqlite3_busy_timeout(h, 5000);
  auto c = std::make_unique<SqliteConnection>(h);
  c->exec("PRAGMA foreign_keys = ON");
  if (path != ":memory:") c->exec("PRAGMA journal_mode = WAL");
  return c;
}

}  // namespace sarac::db
