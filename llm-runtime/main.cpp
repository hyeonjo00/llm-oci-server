#include "core/inference_engine.h"
#include "server/engine_pool.h"
#include "server/logger.h"
#include "server/server.h"

#include <exception>
#include <iostream>
#include <iterator>
#include <string>

int main(int argc, char ** argv) {
    if (argc >= 4 && std::string(argv[1]) == "--serve") {
        int port = 0;
        try {
            port = std::stoi(argv[2]);
        } catch (const std::exception &) {
            std::cerr << "error: invalid port\n";
            return 1;
        }
        if (port <= 0 || port > 65535) {
            std::cerr << "error: port must be 1-65535\n";
            return 1;
        }

        int workers = 1;
        if (argc == 6 && std::string(argv[4]) == "--workers") {
            try {
                workers = std::stoi(argv[5]);
            } catch (const std::exception &) {
                std::cerr << "error: invalid worker count\n";
                return 1;
            }
            if (workers < 1 || workers > 4) {
                std::cerr << "error: workers must be 1-4\n";
                return 1;
            }
        } else if (argc != 4) {
            std::cerr << "usage: " << argv[0] << " <model.gguf>\n";
            std::cerr << "       " << argv[0]
                      << " --serve <port> <model.gguf> [--workers N]\n";
            return 1;
        }

        try {
            llm_runtime::EnginePool pool(argv[3], workers);
            llm_runtime::SseServer server(pool);
            LOG_INFO("[server] workers=" + std::to_string(workers));
            LOG_INFO("[server] model=" + std::string(argv[3]));
            LOG_INFO("[server] max_tokens_limit=1024");
            LOG_INFO("[server] prompt_limit=32768 bytes");
            LOG_INFO("[server] timeout_seconds=30");
            LOG_INFO("[server] retry_after_seconds=2");
            LOG_INFO("[server] NOTE: slow clients occupy a worker until timeout");
            LOG_INFO("[server] listening on 0.0.0.0:" + std::to_string(port));
            server.listen("0.0.0.0", port);
        } catch (const std::exception & ex) {
            std::cerr << "error: " << ex.what() << '\n';
            return 1;
        }
        return 0;
    }

    if (argc != 2) {
        std::cerr << "usage: " << argv[0] << " <model.gguf>\n";
        std::cerr << "       " << argv[0]
                  << " --serve <port> <model.gguf> [--workers N]\n";
        return 1;
    }

    std::string prompt{
        std::istreambuf_iterator<char>(std::cin),
        std::istreambuf_iterator<char>()};

    if (prompt.empty()) {
        std::cerr << "error: prompt is empty\n";
        return 1;
    }

    try {
        llm_runtime::InferenceEngine engine;
        engine.load_model(argv[1]);

        constexpr int kCliMaxTokens = 256;
        engine.generate_stream(prompt, kCliMaxTokens, [](std::string token) {
            std::cout << token << std::flush;
            return true;
        });
    } catch (const std::exception & ex) {
        std::cerr << "error: " << ex.what() << '\n';
        return 1;
    }

    return 0;
}
