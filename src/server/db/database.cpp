#include "server/db/database.h"

namespace sarac::db {

std::unique_ptr<Connection> openSqlite(const std::string& path);  // sqlite.cpp

int64_t Statement::integer(int index) const {
  const Value value = column(index);
  if (auto asInteger = std::get_if<int64_t>(&value)) return *asInteger;
  if (auto asReal = std::get_if<double>(&value)) return static_cast<int64_t>(*asReal);
  if (auto asText = std::get_if<std::string>(&value)) return std::stoll(*asText);
  return 0;
}

double Statement::real(int index) const {
  const Value value = column(index);
  if (auto asReal = std::get_if<double>(&value)) return *asReal;
  if (auto asInteger = std::get_if<int64_t>(&value)) return static_cast<double>(*asInteger);
  if (auto asText = std::get_if<std::string>(&value)) return std::stod(*asText);
  return 0.0;
}

std::string Statement::text(int index) const {
  const Value value = column(index);
  if (auto asText = std::get_if<std::string>(&value)) return *asText;
  if (auto asInteger = std::get_if<int64_t>(&value)) return std::to_string(*asInteger);
  if (auto asReal = std::get_if<double>(&value)) return std::to_string(*asReal);
  if (auto asBlob = std::get_if<Blob>(&value)) return std::string(asBlob->begin(), asBlob->end());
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
