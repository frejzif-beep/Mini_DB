// MiniDB — встроенный веб-сервер для тестирования и демонстрации
//
//  Запускается режимом `minidb --serve`: отдаёт статический интерфейс из
//  папки web/ и JSON-API поверх того же движка Database, что и REPL.
//  Слушает только 127.0.0.1 и обрабатывает запросы по одному (однопоточно),
//  потому что ядро MiniDB не рассчитано на параллельный доступ.

#pragma once

#include "minidb/common/status.hpp"
#include "minidb/exec/database.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace minidb::server {

/// Параметры веб-сервера.
struct WebServerOptions {
    std::string db_path;              ///< путь к файлу БД
    bool create = false;              ///< создать новый файл
    std::size_t buffer_pool_mb = 64;  ///< размер буферного пула
    std::uint16_t port = 8080;        ///< TCP-порт на 127.0.0.1
    std::string web_root;             ///< каталог статики (пусто — искать web/)
};

/// Веб-сервер MiniDB: статический интерфейс и JSON-API.
class WebServer {
public:
    /// Создать сервер с заданными параметрами.
    explicit WebServer(WebServerOptions options);

    /// Открыть файл БД (аналог Repl::open_database).
    [[nodiscard]] Status open_database();

    /// Запустить цикл обработки запросов. Возвращает код возврата процесса.
    int run();

private:
    WebServerOptions options_;
    std::unique_ptr<Database> database_;
};

}  // namespace minidb::server
