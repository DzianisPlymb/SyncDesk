#pragma once
#include <array>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <map>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/md5.h>
#endif
namespace syncfs17 {
using S = std::string;
using Masks = std::vector<S>;
using Inventory =
    std::map<S, S>; // value: D directory, L link, X special, F (metadata only) or F + MD5
struct FileInfo {
    int64_t modified = -1;
    uint64_t size = 0;
    bool sizeKnown = false;
};
using FileTimes = std::map<S, FileInfo>;
inline void osError(const S &path);
inline FileInfo localInfo(int dir, const S &name) {
    struct stat st{};
    if (fstatat(dir, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) < 0)
        osError(name);
    return {st.st_mtime, static_cast<uint64_t>(st.st_size), true};
}
constexpr size_t blockSize = 128 * 1024;
inline void fail(const S &what) {
    throw std::runtime_error(what);
}
inline void osError(const S &path) {
    int n = errno;
    fail(path + " — " +
         (n == EACCES   ? "недостаточно прав"
          : n == ENOSPC ? "нет места"
          : n == ENOENT ? "путь не найден"
                        : strerror(n)));
}
inline void check(const std::atomic_bool &stop) {
    if (stop.load())
        fail("Операция отменена");
}
struct FD {
    int n;
    explicit FD(int v = -1) : n(v) {}
    ~FD() {
        if (n >= 0)
            close(n);
    }
    FD(const FD &) = delete;
    FD(FD &&o) noexcept : n(o.n) {
        o.n = -1;
    }
    void reset(int v) {
        if (n >= 0)
            close(n);
        n = v;
    }
};
inline S parent(const S &p) {
    auto i = p.rfind('/');
    return i == S::npos ? "" : p.substr(0, i);
}
inline S leaf(const S &p) {
    return p.substr(p.rfind('/') + 1);
}
inline void component(const S &s) {
    if (s.empty() || s == "." || s == ".." || s.find('/') != S::npos || s.find('\0') != S::npos)
        fail("Недопустимое имя компонента пути");
}
inline FD walk(int base, const S &path) {
    FD fd(dup(base));
    if (fd.n < 0)
        osError(path);
    for (size_t i = 0; i < path.size();) {
        auto end = path.find('/', i);
        S name = path.substr(i, end - i);
        component(name);
        int next = openat(fd.n, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        if (next < 0)
            osError(path);
        fd.reset(next);
        if (end == S::npos)
            break;
        i = end + 1;
    }
    return fd;
}
inline FD rootDir(const S &path) {
    if (path.empty() || path[0] != '/')
        fail("Укажите абсолютный путь к папке");
    FD root(open("/", O_RDONLY | O_DIRECTORY));
    return walk(root.n, path.substr(1));
}
class Hash {
#ifdef __APPLE__
    CC_MD5_CTX ctx;

  public:
    Hash() {
        CC_MD5_Init(&ctx);
    }
    void add(const void *p, size_t n) {
        CC_MD5_Update(&ctx, p, static_cast<CC_LONG>(n));
    }
    S finish() {
        unsigned char bytes[16];
        CC_MD5_Final(bytes, &ctx);
#else
    MD5_CTX ctx;

  public:
    Hash() {
        MD5_Init(&ctx);
    }
    void add(const void *p, size_t n) {
        MD5_Update(&ctx, p, n);
    }
    S finish() {
        unsigned char bytes[16];
        MD5_Final(bytes, &ctx);
#endif
        S out = "F";
        const char *digits = "0123456789abcdef";
        for (auto c : bytes) {
            out += digits[c >> 4];
            out += digits[c & 15];
        }
        return out;
    }
};
inline FD openFile(int dir, const S &name) {
    FD f(openat(dir, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK));
    if (f.n < 0)
        osError(name);
    struct stat st{};
    if (fstat(f.n, &st) < 0)
        osError(name);
    if (!S_ISREG(st.st_mode))
        fail(name + " — тип файла изменился");
    return f;
}
inline ssize_t readBlock(int f, char *data, size_t n) {
    ssize_t k;
    do {
        k = read(f, data, n);
    } while (k < 0 && errno == EINTR);
    if (k < 0)
        osError("Чтение");
    return k;
}
inline S inspect(int dir, const S &name, const std::atomic_bool &stop, bool digest = true) {
    struct stat st{};
    if (fstatat(dir, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) < 0) {
        if (errno == ENOENT)
            return "";
        osError(name);
    }
    if (S_ISDIR(st.st_mode))
        return "D";
    if (S_ISLNK(st.st_mode))
        return "L";
    if (!S_ISREG(st.st_mode))
        return "X";
    if (!digest)
        return "F";
    FD f = openFile(dir, name);
    Hash hash;
    std::array<char, blockSize> buf;
    while (true) {
        check(stop);
        auto n = readBlock(f.n, buf.data(), buf.size());
        if (!n)
            break;
        hash.add(buf.data(), n);
    }
    return hash.finish();
}
inline void scan(int dir, const S &prefix, const Masks &masks, const std::atomic_bool &stop,
                 Inventory &out, FileTimes &times) {
    // A new directory description keeps the iteration offset independent.
    FD iter(openat(dir, ".", O_RDONLY | O_DIRECTORY));
    if (iter.n < 0)
        osError(prefix);
    DIR *raw = fdopendir(iter.n);
    if (!raw)
        osError(prefix);
    iter.n = -1;
    struct Guard {
        DIR *d;
        ~Guard() {
            closedir(d);
        }
    } guard{raw};
    while (true) {
        check(stop);
        errno = 0;
        auto *item = readdir(raw);
        if (!item) {
            if (errno)
                osError(prefix);
            break;
        }
        S name = item->d_name;
        if (name == "." || name == "..")
            continue;
        bool excluded = false;
        for (auto &mask : masks)
            if (fnmatch(mask.c_str(), name.c_str(), 0) == 0) {
                excluded = true;
                break;
            }
        if (excluded)
            continue;
        S path = prefix + name;
        try {
            S type = inspect(dir, name, stop, false);
            if (type.empty())
                fail("Объект исчез при сравнении");
            out[path] = type;
            if (type.front() == 'F')
                times[path] = localInfo(dir, name);
            if (type == "D") {
                auto sub = walk(dir, name);
                scan(sub.n, path + "/", masks, stop, out, times);
            }
        } catch (const std::exception &e) {
            fail(path + " — " + e.what());
        }
    }
}
} // namespace syncfs17
