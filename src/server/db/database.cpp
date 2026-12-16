#include "server/db/database.h"

namespace sarac::db {

std::unique_ptr<Connection> openSqlite(const std::string& path);  // sqlite.cpp

int64_t Statement::integer(int index) const {
  const Value v = column(index);
  if (auto p = std::get_if<int64_t>(&v)) return *p;
  if (auto p = std::get_if<double>(&v)) return static_cast<int64_t>(*p);
  if (auto p = std::get_if<std::string>(&v)) return std::stoll(*p);
  return 0;
}

double Statement::real(int index) const {
  const Value v = column(index);
  if (auto p = std::get_if<double>(&v)) return *p;
  if (auto p = std::get_if<int64_t>(&v)) return static_cast<double>(*p);
  if (auto p = std::get_if<std::string>(&v)) return std::stod(*p);
  return 0.0;
}

std::string Statement::text(int index) const {
  const Value v = column(index);
  if (auto p = std::get_if<std::string>(&v)) return *p;
  if (auto p = std::get_if<int64_t>(&v)) return std::to_string(*p);
  if (auto p = std::get_if<double>(&v)) return std::to_string(*p);
  if (auto p = std::get_if<Blob>(&v)) return std::string(p->begin(), p->end());
  return {};
}

bool Statement::isNull(int index) const { return std::holds_alternative<Null>(column(index)); }

int64_t Connection::run(std::string_view sql, const std::vector<Value>& params) {
  auto st = prepare(sql);
  for (size_t i = 0; i < params.size(); ++i) st->bind(static_cast<int>(i) + 1, params[i]);
  while (st->step()) {
  }
  return changes();
}

std::optional<Value> Connection::scalar(std::string_view sql, const std::vector<Value>& params) {
  auto st = prepare(sql);
  for (size_t i = 0; i < params.size(); ++i) st->bind(static_cast<int>(i) + 1, params[i]);
  if (!st->step()) return std::nullopt;
  return st->column(0);
}

std::unique_ptr<Connection> open(std::string_view url) {
  constexpr std::string_view kSqlite = "sqlite:";
  if (url.substr(0, kSqlite.size()) == kSqlite) return openSqlite(std::string(url.substr(kSqlite.size())));
  throw Error("database backend not supported: " + std::string(url.substr(0, url.find(':'))));
}

}  // namespace sarac::db
