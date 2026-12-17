// MiniDB — реализация встроенного веб-сервера
//
//  Минимальный HTTP/1.1: отдаёт статические файлы (папка web/) и JSON-API
//  (/api/tables, /api/query) поверх того же движка Database, что и REPL.
//  Слушает только 127.0.0.1 и обрабатывает запросы по одному.

#include "minidb/server/web_server.hpp"

#include "minidb/catalog/catalog.hpp"
#include "minidb/catalog/schema.hpp"
#include "minidb/common/status.hpp"
#include "minidb/common/string_utils.hpp"
#include "minidb/exec/query_result.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/sql/parser.hpp"
#include "minidb/version.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <winsock2.h>
#  include <ws2tcpip.h>
using socket_t = SOCKET;
static const socket_t kInvalidSocket = INVALID_SOCKET;
#else
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <sys/socket.h>
#  include <unistd.h>
using socket_t = int;
static const socket_t kInvalidSocket = -1;
#endif

namespace minidb::server {
namespace {

/// Закрыть сокет.
void close_socket(socket_t handle) {
#if defined(_WIN32)
    ::closesocket(handle);
#else
    ::close(handle);
#endif
}

/// Отправить все байты строки.
void send_all(socket_t handle, std::string_view data) {
    const char* pointer = data.data();
    std::size_t left = data.size();
    while (left > 0) {
        const int written = static_cast<int>(::send(handle, pointer, static_cast<int>(left), 0));
        if (written <= 0) {
            break;
        }
        pointer += written;
        left -= static_cast<std::size_t>(written);
    }
}

/// Экранировать строку для JSON.
std::string json_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (const char ch : text) {
        const auto code = static_cast<unsigned char>(ch);
        switch (code) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (code < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", code);
                    out += buffer;
                } else {
                    out += ch;
                }
        }
    }
    return out;
}

/// Строковый литерал JSON.
std::string jstr(std::string_view text) { return "\"" + json_escape(text) + "\""; }

/// Значение в JSON (NULL, число, bool или строка).
std::string value_json(const Value& value) {
    if (value.is_null()) {
        return "null";
    }
    switch (value.type()) {
        case TypeId::Int: return std::to_string(value.as_int());
        case TypeId::BigInt: return std::to_string(value.as_bigint());
        case TypeId::Double: {
            std::ostringstream os;
            os << value.as_double();
            return os.str();
        }
        case TypeId::Bool: return value.as_bool() ? "true" : "false";
        case TypeId::Varchar: return jstr(value.as_varchar());
        case TypeId::Invalid: break;
    }
    return "null";
}

/// JSON-ответ об ошибке.
std::string error_json(const Status& status) {
    return "{\"ok\":false,\"error\":" + jstr(status.to_string()) + "}";
}

/// JSON-ответ об успешном DDL/DML.
std::string ok_json(std::string_view type, std::string_view summary, std::string_view output,
                    double milliseconds) {
    std::ostringstream os;
    os << "{\"ok\":true,\"type\":" << jstr(type) << ",\"summary\":" << jstr(summary)
       << ",\"output\":" << jstr(output) << ",\"elapsedMs\":" << milliseconds << "}";
    return os.str();
}

/// JSON-ответ на SELECT.
std::string select_json(const exec::SelectResult& result, double milliseconds) {
    std::ostringstream os;
    os << "{\"ok\":true,\"type\":\"select\",\"summary\":" << jstr(result.summary)
       << ",\"elapsedMs\":" << milliseconds << ",\"columns\":[";
    for (std::size_t i = 0; i < result.headers.size(); ++i) {
        os << (i == 0 ? "" : ",") << jstr(result.headers[i]);
    }
    os << "],\"rows\":[";
    for (std::size_t r = 0; r < result.rows.size(); ++r) {
        os << (r == 0 ? "" : ",") << "[";
        for (std::size_t c = 0; c < result.rows[r].size(); ++c) {
            os << (c == 0 ? "" : ",") << value_json(result.rows[r][c]);
        }
        os << "]";
    }
    os << "]}";
    return os.str();
}

/// Разобрать и выполнить одну SQL-инструкцию, вернуть JSON.
std::string execute_statement(Database& db, const std::string& raw_sql) {
    std::string sql = trim_copy(raw_sql);
    if (sql.empty()) {
        return error_json(Status::error(StatusCode::InvalidArgument, "пустой запрос"));
    }
    if (sql.back() != ';') {
        sql += ';';
    }
    auto parsed = sql::Parser::parse(sql);
    if (!parsed.ok()) {
        return error_json(parsed.status());
    }
    const sql::Statement& statement = *parsed.value();
    const auto start = std::chrono::steady_clock::now();
    const auto elapsed = [&start]() {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
    };

    switch (statement.kind()) {
        case sql::StatementKind::CreateTable:
        case sql::StatementKind::DropTable:
        case sql::StatementKind::CreateIndex:
        case sql::StatementKind::DropIndex:
        case sql::StatementKind::DescribeTable: {
            auto result = db.execute_ddl(statement);
            if (!result.ok()) {
                return error_json(result.status());
            }
            return ok_json("ddl", result.value().summary, result.value().output, elapsed());
        }
        case sql::StatementKind::Insert: {
            auto result = db.execute_insert(static_cast<const sql::InsertStmt&>(statement));
            if (!result.ok()) {
                return error_json(result.status());
            }
            return ok_json("insert", result.value().summary, {}, elapsed());
        }
        case sql::StatementKind::Update: {
            auto result = db.execute_update(static_cast<const sql::UpdateStmt&>(statement));
            if (!result.ok()) {
                return error_json(result.status());
            }
            return ok_json("update", result.value().summary, {}, elapsed());
        }
        case sql::StatementKind::Delete: {
            auto result = db.execute_delete(static_cast<const sql::DeleteStmt&>(statement));
            if (!result.ok()) {
                return error_json(result.status());
            }
            return ok_json("delete", result.value().summary, {}, elapsed());
        }
        case sql::StatementKind::Select: {
            auto result = db.execute_select(static_cast<const sql::SelectStmt&>(statement));
            if (!result.ok()) {
                return error_json(result.status());
            }
            return select_json(result.value(), elapsed());
        }
    }
    return error_json(Status::error(StatusCode::NotImplemented, "неизвестная инструкция"));
}

/// Разбить текст на инструкции по `;` (вне строк и комментариев).
std::vector<std::string> split_statements(std::string_view text) {
    std::vector<std::string> statements;
    std::string current;
    bool in_string = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (in_string) {
            current += ch;
            if (ch == '\'') {
                if (i + 1 < text.size() && text[i + 1] == '\'') {
                    current += text[++i];
                } else {
                    in_string = false;
                }
            }
            continue;
        }
        if (ch == '\'') {
            in_string = true;
            current += ch;
            continue;
        }
        if (ch == '-' && i + 1 < text.size() && text[i + 1] == '-') {
            while (i < text.size() && text[i] != '\n') {
                current += text[i];
                ++i;
            }
            continue;
        }
        if (ch == ';') {
            std::string statement = trim_copy(current);
            if (!statement.empty()) {
                statements.push_back(std::move(statement));
            }
            current.clear();
            continue;
        }
        current += ch;
    }
    std::string tail = trim_copy(current);
    if (!tail.empty()) {
        statements.push_back(std::move(tail));
    }
    return statements;
}

/// Выполнить один или несколько запросов (скрипт), вернуть JSON.
std::string handle_query(Database& db, const std::string& raw_sql) {
    const std::vector<std::string> statements = split_statements(raw_sql);
    if (statements.empty()) {
        return error_json(Status::error(StatusCode::InvalidArgument, "пустой запрос"));
    }
    if (statements.size() == 1) {
        return execute_statement(db, statements.front());
    }
    std::ostringstream os;
    os << "{\"ok\":true,\"type\":\"batch\",\"results\":[";
    for (std::size_t i = 0; i < statements.size(); ++i) {
        os << (i == 0 ? "" : ",") << execute_statement(db, statements[i]);
    }
    os << "]}";
    return os.str();
}

/// Пересоздать базу данных (сброс для повторного демо).
std::string handle_reset(std::unique_ptr<Database>& holder, const WebServerOptions& options) {
    const std::string path = holder ? holder->path() : options.db_path;
    if (holder) {
        (void)holder->flush();
        holder.reset();
    }
    std::remove(path.c_str());
    std::remove((path + "-journal").c_str());
    std::remove((path + "-wal").c_str());
    auto opened = Database::open(options.db_path, true, options.buffer_pool_mb * 1024 * 1024);
    if (!opened.ok()) {
        return error_json(opened.status());
    }
    holder = std::move(opened).value();
    return "{\"ok\":true,\"type\":\"reset\",\"summary\":\"база пересоздана\"}";
}

/// Список таблиц со схемами и индексами в JSON.
std::string handle_tables(Database& db) {
    const Catalog& catalog = db.catalog();
    std::ostringstream os;
    os << "{\"ok\":true,\"path\":" << jstr(db.path()) << ",\"tables\":[";
    bool first = true;
    for (const std::string& name : catalog.table_names()) {
        auto table = catalog.find_table(name);
        if (!table.ok()) {
            continue;
        }
        if (!first) {
            os << ",";
        }
        first = false;
        auto rows = db.row_count(name);
        const TableInfo& info = *table.value();
        os << "{\"name\":" << jstr(info.name)
           << ",\"rowCount\":" << (rows.ok() ? std::to_string(rows.value()) : std::string{"0"})
           << ",\"columns\":[";
        const Schema& schema = info.schema;
        for (std::size_t i = 0; i < schema.size(); ++i) {
            const Column& column = schema.at(i);
            os << (i == 0 ? "" : ",") << "{\"name\":" << jstr(column.name)
               << ",\"type\":" << jstr(column.type_sql())
               << ",\"notNull\":" << (column.not_null ? "true" : "false")
               << ",\"primaryKey\":" << (column.primary_key ? "true" : "false")
               << ",\"unique\":" << (column.unique ? "true" : "false") << "}";
        }
        os << "],\"indexes\":[";
        for (std::size_t i = 0; i < info.indexes.size(); ++i) {
            const IndexInfo& index = info.indexes[i];
            os << (i == 0 ? "" : ",") << "{\"name\":" << jstr(index.name)
               << ",\"column\":" << jstr(index.column)
               << ",\"unique\":" << (index.unique ? "true" : "false") << "}";
        }
        os << "]}";
    }
    os << "]}";
    return os.str();
}

/// Прочитать файл целиком; nullopt, если не открылся.
std::optional<std::string> read_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::nullopt;
    }
    std::ostringstream stream;
    stream << file.rdbuf();
    return stream.str();
}

/// Найти и прочитать статический файл в одном из каталогов-кандидатов.
std::optional<std::string> read_asset(const std::string& root, const std::string& name) {
    std::vector<std::string> roots;
    if (!root.empty()) {
        roots.push_back(root);
    }
    roots.push_back("web");
    roots.push_back("../web");
    roots.push_back("../../web");
    for (const std::string& directory : roots) {
        std::string path = directory;
        if (!path.empty() && path.back() != '/' && path.back() != '\\') {
            path += '/';
        }
        path += name;
        if (auto content = read_file(path)) {
            return content;
        }
    }
    return std::nullopt;
}

/// Извлечь строковое поле из простого JSON-объекта.
std::optional<std::string> json_field_string(const std::string& json, const std::string& key) {
    const std::string pattern = "\"" + key + "\"";
    const std::size_t key_pos = json.find(pattern);
    if (key_pos == std::string::npos) {
        return std::nullopt;
    }
    const std::size_t colon = json.find(':', key_pos + pattern.size());
    if (colon == std::string::npos) {
        return std::nullopt;
    }
    const std::size_t quote = json.find('"', colon + 1);
    if (quote == std::string::npos) {
        return std::nullopt;
    }
    std::string out;
    for (std::size_t i = quote + 1; i < json.size(); ++i) {
        const char ch = json[i];
        if (ch == '\\' && i + 1 < json.size()) {
            const char escaped = json[++i];
            switch (escaped) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'u': {
                    unsigned int code = 0;
                    bool valid = true;
                    for (int k = 0; k < 4; ++k) {
                        if (i + 1 >= json.size()) {
                            valid = false;
                            break;
                        }
                        const char digit = json[++i];
                        code <<= 4;
                        if (digit >= '0' && digit <= '9') {
                            code |= static_cast<unsigned int>(digit - '0');
                        } else if (digit >= 'a' && digit <= 'f') {
                            code |= static_cast<unsigned int>(digit - 'a' + 10);
                        } else if (digit >= 'A' && digit <= 'F') {
                            code |= static_cast<unsigned int>(digit - 'A' + 10);
                        } else {
                            valid = false;
                            break;
                        }
                    }
                    if (valid) {
                        if (code < 0x80) {
                            out += static_cast<char>(code);
                        } else if (code < 0x800) {
                            out += static_cast<char>(0xC0 | (code >> 6));
                            out += static_cast<char>(0x80 | (code & 0x3F));
                        } else {
                            out += static_cast<char>(0xE0 | (code >> 12));
                            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                            out += static_cast<char>(0x80 | (code & 0x3F));
                        }
                    }
                    break;
                }
                default: out += escaped; break;
            }
        } else if (ch == '"') {
            return out;
        } else {
            out += ch;
        }
    }
    return std::nullopt;
}

/// Отправить HTTP-ответ.
void send_response(socket_t client, int code, std::string_view status, std::string_view type,
                   const std::string& body) {
    std::string head = "HTTP/1.1 " + std::to_string(code) + " " + std::string{status} + "\r\n";
    head += "Content-Type: " + std::string{type} + "\r\n";
    head += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    head += "Cache-Control: no-store\r\n";
    head += "Connection: close\r\n\r\n";
    send_all(client, head);
    send_all(client, body);
}

/// Отдать статический файл или 404.
void serve_asset(socket_t client, const std::string& root, const std::string& name,
                 std::string_view type) {
    auto content = read_asset(root, name);
    if (!content) {
        send_response(client, 404, "Not Found", "text/plain; charset=utf-8",
                      "не найдено: " + name);
        return;
    }
    send_response(client, 200, "OK", type, *content);
}

/// Обработать одного клиента: разобрать запрос, выполнить и ответить.
void handle_client(socket_t client, std::unique_ptr<Database>& db_holder,
                   const WebServerOptions& options) {
    Database& db = *db_holder;
    const std::string& root = options.web_root;
    std::string request;
    std::array<char, 8192> buffer{};
    std::size_t header_end = std::string::npos;
    while (header_end == std::string::npos) {
        const int read =
            static_cast<int>(::recv(client, buffer.data(), static_cast<int>(buffer.size()), 0));
        if (read <= 0) {
            return;
        }
        request.append(buffer.data(), static_cast<std::size_t>(read));
        header_end = request.find("\r\n\r\n");
        if (request.size() > (1u << 20)) {
            return;
        }
    }

    const std::string head = request.substr(0, header_end);
    const std::size_t line_end = head.find("\r\n");
    const std::string request_line = head.substr(0, line_end);
    const std::size_t first_space = request_line.find(' ');
    const std::size_t second_space =
        first_space == std::string::npos ? std::string::npos : request_line.find(' ', first_space + 1);
    if (first_space == std::string::npos || second_space == std::string::npos) {
        return;
    }
    const std::string method = request_line.substr(0, first_space);
    const std::string path = request_line.substr(first_space + 1, second_space - first_space - 1);

    std::size_t content_length = 0;
    {
        const std::string lower = to_lower_ascii(head);
        const std::size_t pos = lower.find("content-length:");
        if (pos != std::string::npos) {
            content_length =
                static_cast<std::size_t>(std::strtoul(lower.c_str() + pos + 15, nullptr, 10));
        }
    }

    std::string body = request.substr(header_end + 4);
    while (body.size() < content_length) {
        const int read =
            static_cast<int>(::recv(client, buffer.data(), static_cast<int>(buffer.size()), 0));
        if (read <= 0) {
            break;
        }
        body.append(buffer.data(), static_cast<std::size_t>(read));
    }

    if (method == "GET" && (path == "/" || path == "/index.html")) {
        serve_asset(client, root, "index.html", "text/html; charset=utf-8");
    } else if (method == "GET" && path == "/app.js") {
        serve_asset(client, root, "app.js", "application/javascript; charset=utf-8");
    } else if (method == "GET" && path == "/style.css") {
        serve_asset(client, root, "style.css", "text/css; charset=utf-8");
    } else if (method == "GET" && path == "/api/tables") {
        send_response(client, 200, "OK", "application/json; charset=utf-8", handle_tables(db));
    } else if (method == "POST" && path == "/api/query") {
        const auto sql = json_field_string(body, "sql");
        if (!sql) {
            send_response(client, 400, "Bad Request", "application/json; charset=utf-8",
                          error_json(Status::error(StatusCode::InvalidArgument,
                                                   "в теле запроса нет поля sql")));
        } else {
            send_response(client, 200, "OK", "application/json; charset=utf-8",
                          handle_query(db, *sql));
        }
    } else if (method == "POST" && path == "/api/reset") {
        send_response(client, 200, "OK", "application/json; charset=utf-8",
                      handle_reset(db_holder, options));
    } else {
        send_response(client, 404, "Not Found", "text/plain; charset=utf-8", "не найдено");
    }
}

}  // namespace

/// Создать сервер.
WebServer::WebServer(WebServerOptions options) : options_(std::move(options)) {}

/// Открыть файл БД.
Status WebServer::open_database() {
    if (options_.db_path.empty()) {
        return Status::error(StatusCode::InvalidArgument, "не указан путь к файлу БД");
    }
    auto opened =
        Database::open(options_.db_path, options_.create, options_.buffer_pool_mb * 1024 * 1024);
    if (!opened.ok()) {
        return opened.status();
    }
    database_ = std::move(opened).value();
    return Status::success();
}

/// Запустить сервер (блокирующий цикл).
int WebServer::run() {
#if defined(_WIN32)
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "ОШИБКА не удалось инициализировать Winsock\n";
        return 2;
    }
#endif
    const socket_t server = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server == kInvalidSocket) {
        std::cerr << "ОШИБКА не удалось создать сокет\n";
        return 2;
    }
    int yes = 1;
    ::setsockopt(server, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes),
                 sizeof(yes));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(options_.port);
    if (::bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        std::cerr << "ОШИБКА не удалось занять порт " << options_.port << '\n';
        close_socket(server);
        return 2;
    }
    if (::listen(server, 16) != 0) {
        std::cerr << "ОШИБКА не удалось начать прослушивание порта\n";
        close_socket(server);
        return 2;
    }

    std::cout << "MiniDB " << version_string() << " · веб-интерфейс\n"
              << "  адрес: http://127.0.0.1:" << options_.port << "\n"
              << "  база:  " << database_->path() << "\n"
              << "  Ctrl+C — остановить сервер\n"
              << std::flush;

    while (true) {
        const socket_t client = ::accept(server, nullptr, nullptr);
        if (client == kInvalidSocket) {
            continue;
        }
        handle_client(client, database_, options_);
        close_socket(client);
    }
    close_socket(server);
    return 0;
}

}  // namespace minidb::server
