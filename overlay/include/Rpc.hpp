#pragma once

#include <stddef.h>
#include <stdint.h>
#include <functional>
#include <unordered_map>
#include <string>

#ifdef _WIN32
#include "Win32Compat.hpp"
#else
#include <poll.h>
#endif

#define GSR_RPC_MAX_CONNECTIONS 8
#define GSR_RPC_MAX_POLLS (1 + GSR_RPC_MAX_CONNECTIONS) /* +1 to include the socket_fd itself for accept */
#define GSR_RPC_MAX_MESSAGE_SIZE 128

namespace gsr {
    using RpcCallback = std::function<std::string(const std::string &name)>;

    enum class RpcOpenResult {
        OK,
        CONNECTION_REFUSED,
        NOT_RESPONDING,
        ERROR
    };

    class Rpc {
    public:
        struct PollData {
            char buffer[GSR_RPC_MAX_MESSAGE_SIZE];
            int buffer_size = 0;
        };

        struct PollFd {
            intptr_t fd = -1;
            short events = 0;
            short revents = 0;
        };

        Rpc();
        Rpc(const Rpc&) = delete;
        Rpc& operator=(const Rpc&) = delete;
        ~Rpc();

        bool create(const char *name);
        RpcOpenResult open(const char *name);
        bool write(const char *str, size_t size);
        void poll();

        bool add_handler(const std::string &name, RpcCallback callback);
    private:
        void handle_client_data(intptr_t client_fd, PollData &poll_data);
        void close_fd(intptr_t fd);
    private:
        intptr_t socket_fd = 0;
        PollFd polls[GSR_RPC_MAX_POLLS];
        PollData polls_data[GSR_RPC_MAX_POLLS];
        int num_polls = 0;
        std::unordered_map<std::string, RpcCallback> handlers_by_name;
    };
}
