#pragma once
#include "channel.hpp"
#include <arpa/inet.h>
namespace syncfs17 {
// SFTP v3 integers are big-endian. A string is its byte length followed by
// UTF-8 or binary data.
inline S number(uint32_t n) {
    n = htonl(n);
    return S(reinterpret_cast<char *>(&n), 4);
}
inline S offset64(uint64_t n) {
    return number(n >> 32) + number(n);
}
inline S field(const S &s) {
    return number(s.size()) + s;
}
struct Packet {
    S data;
    size_t at = 0;
    S take(size_t n) {
        if (n > data.size() - at)
            fail("Неполный ответ SFTP");
        auto part = data.substr(at, n);
        at += n;
        return part;
    }
    uint32_t integer() {
        auto s = take(4);
        uint32_t n;
        memcpy(&n, s.data(), 4);
        return ntohl(n);
    }
    S string() {
        return take(integer());
    }
    S type(FileInfo *info = nullptr) {
        auto flags = integer();
        if (flags & 1) {
            uint64_t size = static_cast<uint64_t>(integer()) << 32;
            size |= integer();
            if (info) {
                info->size = size;
                info->sizeKnown = true;
            }
        }
        if (flags & 2)
            take(8);
        S kind = "X";
        if (flags & 4) {
            auto m = integer();
            if (S_ISDIR(m))
                kind = "D";
            if (S_ISREG(m))
                kind = "F";
            if (S_ISLNK(m))
                kind = "L";
        }
        if (flags & 8) {
            integer();
            auto modified = integer();
            if (info)
                info->modified = modified;
        }
        if (flags & 0x80000000u)
            for (auto n = integer(); n--;) {
                string();
                string();
            }
        return kind;
    }
};
enum Message {
    Init = 1,
    Version,
    Open,
    Close,
    Read,
    Write,
    Lstat,
    Opendir = 11,
    Readdir,
    Remove,
    Mkdir,
    Rename = 18,
    Status = 101,
    Handle,
    Data,
    Name,
    Attrs,
    Extended = 200
};
struct Reply {
    unsigned type;
    Packet body;
};
class Sftp {
    Channel pipe;
    uint32_t id = 0;
    void io(char *p, size_t n, bool writing) {
        while (n) {
            auto k = writing ? ::write(pipe.fd(), p, n) : ::read(pipe.fd(), p, n);
            if (k < 0 && errno == EINTR)
                continue;
            if (k <= 0)
                fail("Нет связи с SFTP. Проверьте адрес, доверенный ключ сервера и "
                     "ключ входа. " +
                     pipe.diagnostic());
            p += k;
            n -= k;
        }
    }
    Reply exchange(unsigned op, const S &payload, bool init = false) {
        S body(1, static_cast<char>(op));
        if (!init)
            body += number(++id);
        S bytes = field(body + payload);
        io(bytes.data(), bytes.size(), true);
        Packet header{S(4, 0)};
        io(header.data.data(), 4, false);
        auto length = header.integer();
        if (!length || length > 1024 * 1024)
            fail("Недопустимая длина пакета SFTP");
        Packet p{S(length, 0)};
        io(p.data.data(), length, false);
        unsigned type = static_cast<unsigned char>(p.take(1)[0]);
        if (!init && p.integer() != id)
            fail("Нарушен порядок ответов SFTP");
        return {type, std::move(p)};
    }
    Packet request(unsigned op, const S &payload, unsigned expected, int allowed = -1,
                   bool *absent = nullptr) {
        auto r = exchange(op, payload);
        if (absent)
            *absent = false;
        if (r.type == Status) {
            auto code = r.body.integer();
            if (code == 0 && expected == Status)
                return {};
            if (static_cast<int>(code) == allowed && absent) {
                *absent = true;
                return {};
            }
            S message = code == 2   ? "Путь не найден"
                        : code == 3 ? "Недостаточно прав"
                        : code == 8 ? "Сервер не поддерживает операцию"
                                    : "Ошибка SFTP (проверьте права и свободное место)";
            fail(message + " [" + std::to_string(code) + "]: " + r.body.string());
        }
        if (r.type != expected)
            fail("Неожиданный ответ SFTP");
        return std::move(r.body);
    }

  public:
    bool atomicRename = false;
    Sftp(const Config &c, Control &ctl) : pipe(c, ctl) {
        auto r = exchange(Init, number(3), true);
        if (r.type != Version || r.body.integer() != 3)
            fail("Требуется SFTP версии 3");
        while (r.body.at < r.body.data.size()) {
            auto key = r.body.string(), value = r.body.string();
            if (key == "posix-rename@openssh.com" && value == "1")
                atomicRename = true;
        }
    }
    S kind(const S &p, FileInfo *info = nullptr) {
        bool missing;
        auto a = request(Lstat, field(p), Attrs, 2, &missing);
        return missing ? "" : a.type(info);
    }
    void parents(const S &path) {
        for (size_t i = 1; i <= path.size(); ++i)
            if (i == path.size() || path[i] == '/') {
                auto dir = path.substr(0, i);
                if (kind(dir) != "D")
                    fail(dir + " — нужен существующий каталог без символических ссылок");
            }
    }
    S open(const S &p, bool create) {
        // WRITE | CREAT | EXCL prevents collisions; new files are private by
        // default.
        return request(Open,
                       field(p) + number(create ? 42 : 1) +
                           (create ? number(4) + number(0600) : number(0)),
                       Handle)
            .string();
    }
    void close(const S &h) {
        request(Close, field(h), Status);
    }
    void write(const S &h, uint64_t pos, const S &b) {
        request(Write, field(h) + offset64(pos) + field(b), Status);
    }
    void setTime(const S &p, uint32_t modified) {
        request(9 /* SETSTAT */, field(p) + number(8) + number(modified) + number(modified),
                Status);
    }
    template <typename Consumer> S readFile(const S &p, Control &ctl, Consumer consume) {
        auto h = open(p, false);
        uint64_t offset = 0;
        Hash hash;
        try {
            while (true) {
                check(ctl.stop);
                bool end;
                auto r = request(Read, field(h) + offset64(offset) + number(32768), Data, 1, &end);
                if (end)
                    break;
                auto data = r.string();
                if (data.empty())
                    fail("Пустой блок SFTP");
                hash.add(data.data(), data.size());
                consume(data);
                offset += data.size();
            }
        } catch (...) {
            try {
                close(h);
            } catch (...) {
            }
            throw;
        }
        close(h);
        return hash.finish();
    }
    S digest(const S &p, Control &ctl) {
        return readFile(p, ctl, [](const S &) {});
    }
    template <typename Visitor> void list(const S &dir, Control &ctl, Visitor visit) {
        auto h = request(Opendir, field(dir), Handle).string();
        while (true) {
            check(ctl.stop);
            bool end;
            auto p = request(Readdir, field(h), Name, 1, &end);
            if (end)
                break;
            for (auto n = p.integer(); n--;) {
                S name = p.string();
                p.string();
                auto type = p.type();
                if (name == "." || name == "..")
                    continue;
                component(name);
                visit(name, type);
            }
        }
        close(h);
    }
    void scan(const S &root, const S &prefix, const Masks &masks, Control &ctl, Inventory &out,
              FileTimes &times) {
        auto dir = root + (prefix.empty() ? "" : "/" + prefix);
        std::vector<S> names;
        list(dir, ctl, [&](const S &name, const S &) {
            for (auto &mask : masks)
                if (fnmatch(mask.c_str(), name.c_str(), 0) == 0)
                    return;
            names.push_back(name);
        });
        for (auto &name : names) {
            auto rel = prefix.empty() ? name : prefix + "/" + name;
            auto path = root + "/" + rel;
            try {
                FileInfo info;
                auto k = kind(path, &info);
                if (k == "F")
                    times[rel] = info;
                if (k.empty())
                    fail("Объект исчез во время сравнения");
                out[rel] = k;
                if (k == "D")
                    scan(root, rel, masks, ctl, out, times);
            } catch (const std::exception &e) {
                fail(rel + " — " + e.what());
            }
        }
    }
    void mkdir(const S &p) {
        request(Mkdir, field(p) + number(4) + number(0700), Status);
    }
    void remove(const S &p) {
        request(Remove, field(p), Status);
    }
    void commit(const S &from, const S &to, bool update) {
        if (update)
            request(Extended, field("posix-rename@openssh.com") + field(from) + field(to), Status);
        else
            request(Rename, field(from) + field(to), Status);
    }
};
} // namespace syncfs17
