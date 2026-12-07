#include "../include/Rpc.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <string.h>
#include <errno.h>
#include <stddef.h>

#ifdef _WIN32

#include "../include/Win32Compat.hpp"

namespace gsr {
    static const int connect_timeout_ms = 1000;
    static const int write_timeout_ms = 1000;

    static void ensure_winsock_initialized() {
        static bool initialized = false;
        if(!initialized) {
            WSADATA data;
            WSAStartup(MAKEWORD(2, 2), &data);
            initialized = true;
        }
    }

    static bool build_socket_path(const char *name, std::string &path) {
        char temp_dir[MAX_PATH * 4]{};
        const DWORD length = GetTempPathA((DWORD)sizeof(temp_dir), temp_dir);
        std::string dir = length > 0 ? std::string(temp_dir, length) : std::string(".");
        while(!dir.empty() && (dir.back() == '\\' || dir.back() == '/'))
            dir.pop_back();

        path = dir + "\\" + name + ".sock";
        if(path.size() >= sizeof(((struct sockaddr_un*)0)->sun_path))
            return false;
        return true;
    }

    static bool make_address(const char *name, struct sockaddr_un &addr, int &addrlen) {
        std::string path;
        if(!build_socket_path(name, path))
            return false;

        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path.c_str());
        addrlen = (int)(offsetof(struct sockaddr_un, sun_path) + strlen(addr.sun_path) + 1);
        return true;
    }

    static void set_socket_nonblocking(SOCKET socket_fd) {
        u_long enabled = 1;
        ioctlsocket(socket_fd, FIONBIO, &enabled);
    }

    static bool send_all(SOCKET fd, const char *data, size_t size) {
        size_t offset = 0;
        while(offset < size) {
            const int sent = send(fd, data + offset, (int)(size - offset), 0);
            if(sent > 0) {
                offset += (size_t)sent;
                continue;
            }
            if(sent == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
                fd_set write_fds;
                FD_ZERO(&write_fds);
                FD_SET(fd, &write_fds);
                timeval timeout{};
                timeout.tv_sec = 1;
                if(select(0, NULL, &write_fds, NULL, &timeout) <= 0)
                    return false;
                continue;
            }
            return false;
        }
        return true;
    }

    Rpc::Rpc() {
        ensure_winsock_initialized();
        num_polls = 0;
    }

    Rpc::~Rpc() {
        for(int i = 1; i < num_polls; ++i) {
            if(polls[i].fd > 0)
                close_fd(polls[i].fd);
        }
        if(socket_fd > 0)
            close_fd(socket_fd);
        socket_fd = 0;
        // The unix socket file is removed by create()'s next caller or by the
        // OS temp cleanup when the process exits.
    }

    void Rpc::close_fd(intptr_t fd) {
        if(fd > 0)
            closesocket((SOCKET)fd);
    }

    bool Rpc::create(const char *name) {
        if(socket_fd > 0) {
            fprintf(stderr, "Error: Rpc::create: already created/opened\n");
            return false;
        }

        struct sockaddr_un addr;
        int addrlen = 0;
        if(!make_address(name, addr, addrlen)) {
            fprintf(stderr, "Error: Rpc::create: name too long\n");
            return false;
        }

        DeleteFileA(addr.sun_path);

        const SOCKET fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if(fd == INVALID_SOCKET) {
            fprintf(stderr, "Error: Rpc::create: failed to create socket, error: %d\n", WSAGetLastError());
            return false;
        }

        if(bind(fd, (const struct sockaddr*)&addr, addrlen) == SOCKET_ERROR) {
            fprintf(stderr, "Error: Rpc::create: failed to bind, error: %d\n", WSAGetLastError());
            closesocket(fd);
            return false;
        }

        if(listen(fd, GSR_RPC_MAX_CONNECTIONS) == SOCKET_ERROR) {
            fprintf(stderr, "Error: Rpc::create: failed to listen, error: %d\n", WSAGetLastError());
            closesocket(fd);
            DeleteFileA(addr.sun_path);
            return false;
        }

        set_socket_nonblocking(fd);
        socket_fd = (intptr_t)fd;

        polls[0].fd = socket_fd;
        polls[0].events = 1;
        polls[0].revents = 0;
        ++num_polls;
        return true;
    }

    RpcOpenResult Rpc::open(const char *name) {
        if(socket_fd > 0) {
            fprintf(stderr, "Error: Rpc::open: already created/opened\n");
            return RpcOpenResult::ERROR;
        }

        struct sockaddr_un addr;
        int addrlen = 0;
        if(!make_address(name, addr, addrlen)) {
            fprintf(stderr, "Error: Rpc::open: name too long\n");
            return RpcOpenResult::ERROR;
        }

        const SOCKET fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if(fd == INVALID_SOCKET)
            return RpcOpenResult::ERROR;

        set_socket_nonblocking(fd);
        if(connect(fd, (const struct sockaddr*)&addr, addrlen) == 0) {
            socket_fd = (intptr_t)fd;
            return RpcOpenResult::OK;
        }

        int error = WSAGetLastError();
        if(error == WSAEWOULDBLOCK) {
            for(int waited_ms = 0;; waited_ms += 10) {
                fd_set write_fds;
                FD_ZERO(&write_fds);
                FD_SET(fd, &write_fds);
                timeval timeout{};
                timeout.tv_sec = 0;
                timeout.tv_usec = 10 * 1000;
                const int select_result = select(0, NULL, &write_fds, NULL, &timeout);
                if(select_result > 0 && FD_ISSET(fd, &write_fds)) {
                    int socket_error = 0;
                    int socket_error_size = sizeof(socket_error);
                    getsockopt(fd, SOL_SOCKET, SO_ERROR, (char*)&socket_error, &socket_error_size);
                    if(socket_error == 0) {
                        socket_fd = (intptr_t)fd;
                        return RpcOpenResult::OK;
                    }
                    error = socket_error;
                    break;
                }

                if(waited_ms >= connect_timeout_ms)
                    break;
                Sleep(10);
            }
        }

        closesocket(fd);
        if(error == WSAEWOULDBLOCK || error == WSAETIMEDOUT)
            return RpcOpenResult::NOT_RESPONDING;
        if(error == WSAECONNREFUSED)
            return RpcOpenResult::ERROR;

        fprintf(stderr, "Error: Rpc::open: failed to connect, error: %d\n", error);
        return RpcOpenResult::ERROR;
    }

    bool Rpc::write(const char *str, size_t size) {
        if(socket_fd <= 0) {
            fprintf(stderr, "Error: Rpc::write: unix domain socket not created/opened yet\n");
            return false;
        }

        size_t offset = 0;
        while(offset < size) {
            const int bytes_written = send((SOCKET)socket_fd, str + offset, (int)(size - offset), 0);
            if(bytes_written > 0) {
                offset += (size_t)bytes_written;
            } else if(bytes_written == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
                fd_set write_fds;
                FD_ZERO(&write_fds);
                FD_SET((SOCKET)socket_fd, &write_fds);
                timeval timeout{};
                timeout.tv_sec = write_timeout_ms / 1000;
                timeout.tv_usec = (write_timeout_ms % 1000) * 1000;
                if(select(0, NULL, &write_fds, NULL, &timeout) <= 0)
                    return false;
            } else {
                return false;
            }
        }
        return true;
    }

    void Rpc::poll() {
        if(socket_fd <= 0)
            return;

        for(;;) {
            fd_set read_fds;
            FD_ZERO(&read_fds);
            SOCKET max_fd = 0;
            for(int i = 0; i < num_polls; ++i) {
                if(polls[i].fd <= 0)
                    continue;
                FD_SET((SOCKET)polls[i].fd, &read_fds);
                if((SOCKET)polls[i].fd > max_fd)
                    max_fd = (SOCKET)polls[i].fd;
            }

            timeval timeout{};
            timeout.tv_sec = 0;
            timeout.tv_usec = 0;
            const int ready = select(0, &read_fds, NULL, NULL, &timeout);
            if(ready <= 0)
                return;

            for(int i = 0; i < num_polls; ++i) {
                polls[i].revents = 0;
                if(polls[i].fd > 0 && FD_ISSET((SOCKET)polls[i].fd, &read_fds))
                    polls[i].revents = 1;
            }

            bool did_work = false;
            for(int i = 0; i < num_polls; ++i) {
                if(!(polls[i].revents & 1))
                    continue;

                if(polls[i].fd == socket_fd) {
                    const SOCKET client_fd = accept((SOCKET)socket_fd, NULL, NULL);
                    if(client_fd == INVALID_SOCKET)
                        continue;
                    if(num_polls >= GSR_RPC_MAX_POLLS) {
                        closesocket(client_fd);
                    } else {
                        set_socket_nonblocking(client_fd);
                        polls[num_polls].fd = (intptr_t)client_fd;
                        polls[num_polls].events = 1;
                        polls[num_polls].revents = 0;
                        ++num_polls;
                    }
                    did_work = true;
                    continue;
                }

                char buffer[GSR_RPC_MAX_MESSAGE_SIZE];
                PollData &poll_data = polls_data[i];
                const int bytes_read = recv((SOCKET)polls[i].fd, buffer, (int)(sizeof(buffer) - poll_data.buffer_size), 0);
                if(bytes_read <= 0) {
                    if(bytes_read == 0 || (WSAGetLastError() != WSAEWOULDBLOCK && WSAGetLastError() != WSAEINTR)) {
                        close_fd(polls[i].fd);
                        polls[i] = polls[num_polls - 1];
                        polls_data[i].buffer_size = polls_data[num_polls - 1].buffer_size;
                        memcpy(polls_data[i].buffer, polls_data[num_polls - 1].buffer, (size_t)polls_data[num_polls - 1].buffer_size);
                        --num_polls;
                        polls[num_polls].fd = 0;
                        polls[num_polls].events = 0;
                        polls[num_polls].revents = 0;
                        polls_data[num_polls].buffer_size = 0;
                        --i;
                    }
                    did_work = true;
                    continue;
                }

                memcpy(poll_data.buffer + poll_data.buffer_size, buffer, (size_t)bytes_read);
                poll_data.buffer_size += bytes_read;
                const char *newline_p = (const char*)memchr(poll_data.buffer, '\n', (size_t)poll_data.buffer_size);
                if(!newline_p) {
                    if(poll_data.buffer_size >= GSR_RPC_MAX_MESSAGE_SIZE)
                        poll_data.buffer_size = 0;
                    continue;
                }

                const size_t command_size = (size_t)(newline_p - poll_data.buffer);
                std::string name(poll_data.buffer, command_size);
                memmove(poll_data.buffer, newline_p + 1, (size_t)poll_data.buffer_size - (command_size + 1));
                poll_data.buffer_size -= (int)(command_size + 1);

                auto it = handlers_by_name.find(name);
                if(it != handlers_by_name.end()) {
                    const std::string response = it->second(name);
                    if(!response.empty())
                        send_all((SOCKET)polls[i].fd, response.data(), response.size());
                }
                did_work = true;
            }

            if(!did_work)
                return;
        }
    }

    void Rpc::handle_client_data(intptr_t client_fd, PollData &poll_data) {
        char *write_buffer = poll_data.buffer + poll_data.buffer_size;
        const int num_bytes_read = recv((SOCKET)client_fd, write_buffer, (int)(sizeof(poll_data.buffer) - poll_data.buffer_size), 0);
        if(num_bytes_read <= 0)
            return;

        poll_data.buffer_size += num_bytes_read;
        const char *newline_p = (const char*)memchr(write_buffer, '\n', (size_t)num_bytes_read);
        if(!newline_p)
            return;

        const size_t command_size = (size_t)(newline_p - poll_data.buffer);
        std::string name(poll_data.buffer, command_size);
        memmove(poll_data.buffer, newline_p + 1, (size_t)poll_data.buffer_size - (command_size + 1));
        poll_data.buffer_size -= (int)(command_size + 1);

        auto it = handlers_by_name.find(name);
        if(it == handlers_by_name.end())
            return;

        const std::string response = it->second(name);
        if(!response.empty())
            send_all((SOCKET)client_fd, response.data(), response.size());
    }

    bool Rpc::add_handler(const std::string &name, RpcCallback callback) {
        return handlers_by_name.insert(std::make_pair(name, std::move(callback))).second;
    }
}

#else // !_WIN32

#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>

namespace gsr {
    static const int connect_timeout_ms = 1000;
    static const int write_timeout_ms = 1000;

    static bool build_abstract_address(const char *name, struct sockaddr_un *addr, socklen_t *addrlen_out) {
        char dir[PATH_MAX];
        const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
        if(runtime_dir)
            snprintf(dir, sizeof(dir), "%s", runtime_dir);
        else
            snprintf(dir, sizeof(dir), "/run/user/%d", geteuid());

        if(access(dir, F_OK) != 0)
            snprintf(dir, sizeof(dir), "/tmp");

        char path[PATH_MAX];
        const int path_len = snprintf(path, sizeof(path), "%s/%s", dir, name);
        if(path_len <= 0)
            return false;
        if((size_t)path_len + 1 > sizeof(addr->sun_path))
            return false;

        memset(addr, 0, sizeof(*addr));
        addr->sun_family = AF_UNIX;
        addr->sun_path[0] = '\0';
        memcpy(addr->sun_path + 1, path, (size_t)path_len);
        *addrlen_out = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)path_len);
        return true;
    }

    Rpc::Rpc() {
        num_polls = 0;
    }

    Rpc::~Rpc() {
        for(int i = 1; i < num_polls; ++i) {
            if(polls[i].fd > 0)
                close_fd(polls[i].fd);
        }
        if(socket_fd > 0)
            close_fd(socket_fd);
    }

    void Rpc::close_fd(intptr_t fd) {
        if(fd > 0)
            close((int)fd);
    }

    bool Rpc::create(const char *name) {
        if(socket_fd > 0) {
            fprintf(stderr, "Error: Rpc::create: already created/opened\n");
            return false;
        }

        struct sockaddr_un addr;
        socklen_t addrlen = 0;
        if(!build_abstract_address(name, &addr, &addrlen)) {
            fprintf(stderr, "Error: Rpc::create: name too long\n");
            return false;
        }

        socket_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if(socket_fd <= 0) {
            fprintf(stderr, "Error: Rpc::create: failed to create socket, error: %s\n", strerror(errno));
            return false;
        }

        if(bind((int)socket_fd, (struct sockaddr*)&addr, addrlen) == -1) {
            const int err = errno;
            close_fd(socket_fd);
            socket_fd = 0;

            fprintf(stderr, "Error: Rpc::create: failed to bind, error: %s\n", strerror(err));
            return false;
        }

        if(listen((int)socket_fd, GSR_RPC_MAX_CONNECTIONS) == -1) {
            const int err = errno;
            close_fd(socket_fd);
            socket_fd = 0;

            fprintf(stderr, "Error: Rpc::create: failed to listen, error: %s\n", strerror(err));
            return false;
        }

        polls[0].fd = socket_fd;
        polls[0].events = POLLIN;
        polls[0].revents = 0;
        ++num_polls;

        return true;
    }

    RpcOpenResult Rpc::open(const char *name) {
        if(socket_fd > 0) {
            fprintf(stderr, "Error: Rpc::open: already created/opened\n");
            return RpcOpenResult::ERROR;
        }

        struct sockaddr_un addr;
        socklen_t addrlen = 0;
        if(!build_abstract_address(name, &addr, &addrlen)) {
            fprintf(stderr, "Error: Rpc::open: name too long\n");
            return RpcOpenResult::ERROR;
        }

        socket_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if(socket_fd <= 0) {
            fprintf(stderr, "Error: Rpc::open: failed to create socket, error: %s\n", strerror(errno));
            return RpcOpenResult::ERROR;
        }

        for(int waited_ms = 0;; waited_ms += 10) {
            if(connect((int)socket_fd, (struct sockaddr*)&addr, addrlen) == 0)
                return RpcOpenResult::OK;

            const int err = errno;
            if(err == EWOULDBLOCK && waited_ms < connect_timeout_ms) {
                usleep(10 * 1000);
                continue;
            }

            close_fd(socket_fd);
            socket_fd = 0;
            if(err == EWOULDBLOCK)
                return RpcOpenResult::NOT_RESPONDING;

            if(err != ENOENT && err != ECONNREFUSED)
                fprintf(stderr, "Error: Rpc::open: failed to connect, error: %s\n", strerror(err));
            return RpcOpenResult::ERROR;
        }
    }

    bool Rpc::write(const char *str, size_t size) {
        if(socket_fd <= 0) {
            fprintf(stderr, "Error: Rpc::write: unix domain socket not created/opened yet\n");
            return false;
        }

        size_t offset = 0;
        while(offset < size) {
            const ssize_t bytes_written = send((int)socket_fd, str + offset, size - offset, MSG_NOSIGNAL);
            if(bytes_written > 0) {
                offset += bytes_written;
            } else if(bytes_written == -1 && errno == EWOULDBLOCK) {
                struct pollfd poll_fd = { (int)socket_fd, POLLOUT, 0 };
                if(::poll(&poll_fd, 1, write_timeout_ms) <= 0)
                    return false;
            } else if(bytes_written == -1 && errno != EINTR) {
                return false;
            }
        }
        return true;
    }

    void Rpc::poll() {
        if(socket_fd <= 0)
            return;

        std::string name;
        for(;;) {
            struct pollfd poll_fds[GSR_RPC_MAX_POLLS];
            for(int i = 0; i < num_polls; ++i) {
                poll_fds[i].fd = (int)polls[i].fd;
                poll_fds[i].events = polls[i].events;
                poll_fds[i].revents = 0;
            }

            if(::poll(poll_fds, num_polls, 0) <= 0)
                return;

            for(int i = 0; i < num_polls; ++i) {
                polls[i].revents = poll_fds[i].revents;
                if(poll_fds[i].fd == (int)socket_fd) {
                    if(polls[i].revents & (POLLERR|POLLHUP)) {
                        close_fd(socket_fd);
                        socket_fd = 0;
                        return;
                    }

                    const int client_fd = accept4((int)socket_fd, NULL, NULL, SOCK_CLOEXEC);
                    if(num_polls >= GSR_RPC_MAX_POLLS) {
                        if(errno != EWOULDBLOCK)
                            fprintf(stderr, "Error: Rpc::poll: unable to accept more clients, error: %s\n", strerror(errno));
                        if(client_fd > 0)
                            close(client_fd);
                    } else {
                        polls[num_polls].fd = client_fd;
                        polls[num_polls].events = POLLIN;
                        polls[num_polls].revents = 0;
                        ++num_polls;
                    }
                    continue;
                }

                if(polls[i].revents & POLLIN)
                    handle_client_data(polls[i].fd, polls_data[i]);

                if(polls[i].revents & (POLLERR|POLLHUP)) {
                    close_fd(polls[i].fd);
                    polls[i] = polls[num_polls - 1];

                    memcpy(polls_data[i].buffer, polls_data[num_polls - 1].buffer, polls_data[num_polls - 1].buffer_size);
                    polls_data[i].buffer_size = polls_data[num_polls - 1].buffer_size;

                    --num_polls;
                    polls[num_polls].fd = 0;
                    polls[num_polls].events = 0;
                    polls[num_polls].revents = 0;
                    polls_data[num_polls].buffer_size = 0;
                    --i;
                }

                polls[i].revents = 0;
            }
        }
    }

    void Rpc::handle_client_data(intptr_t client_fd, PollData &poll_data) {
        char *write_buffer = poll_data.buffer + poll_data.buffer_size;
        const ssize_t num_bytes_read = read((int)client_fd, write_buffer, sizeof(poll_data.buffer) - poll_data.buffer_size);
        if(num_bytes_read <= 0)
            return;

        poll_data.buffer_size += num_bytes_read;
        const char *newline_p = (const char*)memchr(write_buffer, '\n', num_bytes_read);
        if(!newline_p)
            return;

        const size_t command_size = newline_p - poll_data.buffer;
        std::string name;
        name.assign(poll_data.buffer, command_size);
        memmove(poll_data.buffer, newline_p + 1, poll_data.buffer_size - (command_size + 1));
        poll_data.buffer_size -= (command_size + 1);

        auto it = handlers_by_name.find(name);
        if(it == handlers_by_name.end())
            return;

        const std::string response = it->second(name);
        if(!response.empty()) {
            size_t sent_total = 0;
            while(sent_total < response.size()) {
                const ssize_t sent = send((int)client_fd, response.data() + sent_total,
                                          response.size() - sent_total,
                                          MSG_NOSIGNAL | MSG_DONTWAIT);
                if(sent > 0) {
                    sent_total += (size_t)sent;
                } else if(sent == -1 && errno == EINTR) {
                    continue;
                } else {
                    break;
                }
            }
        }
    }

    bool Rpc::add_handler(const std::string &name, RpcCallback callback) {
        return handlers_by_name.insert(std::make_pair(name, std::move(callback))).second;
    }
}

#endif
