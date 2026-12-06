#pragma once
#include "local.hpp"
#include <filesystem>

#include <set>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
extern char **environ;
namespace syncfs17 {
namespace fs = std::filesystem;
struct Config {
    S source, target, host, user, port;
    Masks masks;
};
struct Control {
    std::atomic_bool stop{false};
    void cancel() {
        stop.store(true);
    }
};
inline bool loopback(const S &h) {
    return h == "localhost" || h == "127.0.0.1" || h == "::1";
}
inline void validate(const Config &c) {
    if (c.host.empty() || c.host[0] == '-' ||
        c.host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTU"
                                 "VWXYZ0123456789.:_%-") != S::npos)
        fail("Проверьте адрес сервера");
    if (c.user.empty() || c.user[0] == '-' ||
        c.user.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTU"
                                 "VWXYZ0123456789._-") != S::npos)
        fail("Проверьте имя пользователя");
    if (c.port.empty() || c.port.size() > 5 || c.port.find_first_not_of("0123456789") != S::npos ||
        std::stoi(c.port) < 1 || std::stoi(c.port) > 65535)
        fail("Порт должен быть от 1 до 65535");
    if (c.target.empty() || c.target.front() != '/')
        fail("Введите абсолютный путь к существующей папке на ПК");
}
class Channel {

    FD socketFD, log;
    pid_t pid = -1;
    void finish() {
        if (pid <= 0)
            return;
        kill(pid, SIGKILL);
        socketFD.reset(-1);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
        }
        pid = -1;
    }

  public:
    int fd() const {
        return socketFD.n;
    }
    S diagnostic() const {
        char msg[2049]{};
        pread(log.n, msg, 2048, 0);
        return msg;
    }
    Channel(const Config &c, Control &ctl) {
        check(ctl.stop);
        validate(c);
        char tmp[] = "/tmp/foldersync-log-XXXXXX";
        log.reset(mkstemp(tmp));
        if (log.n < 0)
            osError("Журнал SSH");
        unlink(tmp);
        int sv[2];
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0)
            osError("Канал SSH");
        socketFD.reset(sv[0]);
        FD other(sv[1]);
        std::vector<S> args = {"/usr/bin/ssh",           "-T",
                               "-oBatchMode=yes",        "-oStrictHostKeyChecking=yes",
                               "-oConnectTimeout=8",     "-oServerAliveInterval=5",
                               "-oServerAliveCountMax=2"};
        if (auto *cfg = getenv("SYNCDESK_SSH_CONFIG")) {
            args.push_back("-F");
            args.push_back(cfg);
        }
        args.insert(args.end(), {"-s", "-p", c.port, "-l", c.user, "--", c.host, "sftp"});
#ifdef SYNCDESK_PROTOCOL_TEST
        args = {"/usr/libexec/sftp-server"};
#endif
        int on = 1;
        if (setsockopt(socketFD.n, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) < 0)
            osError("Канал SSH");
        timeval timeout{30, 0};
        for (auto option : {SO_RCVTIMEO, SO_SNDTIMEO})
            if (setsockopt(socketFD.n, SOL_SOCKET, option, &timeout, sizeof(timeout)) < 0)
                osError("Тайм-аут канала SSH");
        std::vector<char *> argv;
        for (auto &a : args)
            argv.push_back(a.data());
        argv.push_back(nullptr);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, other.n, 0);
        posix_spawn_file_actions_adddup2(&actions, other.n, 1);
        posix_spawn_file_actions_adddup2(&actions, log.n, 2);
        posix_spawn_file_actions_addclose(&actions, other.n);
        posix_spawn_file_actions_addclose(&actions, socketFD.n);
        posix_spawn_file_actions_addclose(&actions, log.n);
        int err = posix_spawn(&pid, argv[0], &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        if (err)
            fail(strerror(err));
        other.reset(-1);
    }
    ~Channel() {
        finish();
    }
};
} // namespace syncfs17
