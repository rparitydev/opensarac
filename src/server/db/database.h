// Database abstraction of the OpenSARAC server: the server talks only to `db::Connection`;
// backends (SQLite now, PostgreSQL or others later) implement it. docs/database.md
//
// Portability rules for SQL written against this interface:
//  - parameters are always `?` (backends translate, e.g. to $1.. for PostgreSQL);
//  - column types in DDL come from Connection::typeName (no backend-specific types in shared SQL);
//  - no backend-generated keys (the server allocates its own ids, like the original CommonData.MaxPlayerIndex);
//  - no UPSERT / RETURNING / LIMIT-OFFSET dialects in shared SQL; write portable SELECT + UPDATE/INSERT instead.
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace sarac::db {

struct Null {};
using Blob = std::vector<uint8_t>;
using Value = std::variant<Null, int64_t, double, std::string, Blob>;

// Every backend failure (open, prepare, step, constraint) is reported as Error with the backend message.
struct Error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

enum class ColumnType { Integer, BigInt, Real, Text, Blob };

// A prepared statement. bind indices are 1-based (`?` order); step advances to the next row (false = done).
class Statement {
public:
  virtual ~Statement() = default;
  virtual void bind(int index, const Value& value) = 0;
  virtual bool step() = 0;
  virtual void reset() = 0;  // ready to run again; bindings stay
  virtual int columnCount() const = 0;
  virtual Value column(int index) const = 0;  // 0-based, current row
  // convenience accessors (Null -> 0 / "" / empty)
  int64_t integer(int index) const;
  double real(int index) const;
  std::string text(int index) const;
  bool isNull(int index) const;
};

class Connection {
public:
  virtual ~Connection() = default;
  virtual std::string_view backend() const = 0;  // "sqlite", later "postgresql", ...
  virtual void exec(std::string_view sql) = 0;  // one or more statements without parameters
  virtual std::unique_ptr<Statement> prepare(std::string_view sql) = 0;
  virtual std::string typeName(ColumnType type, int length = 0) const = 0;  // DDL type for this backend
  virtual void begin() = 0;
  virtual void commit() = 0;
  virtual void rollback() = 0;
  virtual int64_t changes() const = 0;  // rows touched by the last INSERT/UPDATE/DELETE

  // Prepare, bind all parameters in order and run to completion; returns changes.
  int64_t run(std::string_view sql, const std::vector<Value>& params = {});
  // First column of the first row (nullopt without a row).
  std::optional<Value> scalar(std::string_view sql, const std::vector<Value>& params = {});
};

// RAII transaction: rolls back unless commit was called.
class Transaction {
public:
 explicit Transaction(Connection& conn) : c_(conn) { c_.begin(); }
 ~Transaction() {
   if (!done_) {
     try {
       c_.rollback();
     } catch (...) {}
   }
  }
  void commit() { c_.commit(); done_ = true; }
  Transaction(const Transaction&) = delete;
  Transaction& operator=(const Transaction&) = delete;

private:
  Connection& c_;
  bool done_ = false;
};

// Opens a database by URL: "sqlite:<path>" or "sqlite::memory:". Other schemes (e.g. "postgresql://...") throw Error
// until their backend exists.
std::unique_ptr<Connection> open(std::string_view url);

}  // namespace sarac::db
