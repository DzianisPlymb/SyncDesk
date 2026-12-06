#include "api.h"
#include "plan.hpp"
#include "sftp.hpp"
#include <algorithm>
#include <sstream>
#include <uuid/uuid.h>
namespace syncfs17 {
static bool isTextFile(const S &path) {
    auto extension = fs::path(path).extension().string();
    for (char &c : extension)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return extension == ".txt" || extension == ".md" || extension == ".ini";
}
struct Job {
    Config cfg;
    Control ctl;
    Plan plan;
    std::vector<S> results;
    std::vector<S> folders;
    S message;
    int directions = 1;
    bool ready = false;
    int sent = 0, skipped = 0, conflicts = 0;
    dev_t device{};
    ino_t inode{};
    S summary() const {
        return "Передано файлов: " + std::to_string(sent) +
               " · Пропущено файлов: " + std::to_string(skipped) +
               " · Конфликтных строк: " + std::to_string(conflicts);
    }
    void roots(Sftp &server) {
        auto &root = cfg.target;
        if (root.size() < 2 || fs::path(root).lexically_normal().string() != root ||
            root.back() == '/')
            fail("Укажите абсолютный нормализованный путь к отдельной папке "
                 "назначения");
        server.parents(root);
        if (loopback(cfg.host) && fs::exists(root)) {
            auto a = fs::canonical(cfg.source), b = fs::canonical(root);
            auto nested = [](const fs::path &p, const fs::path &base) {
                auto rel = p.lexically_relative(base);
                return !rel.empty() && *rel.begin() != "..";
            };
            if (nested(a, b) || nested(b, a))
                fail("Для localhost нужны две отдельные невложенные папки");
        }
    }
    void compare() {
        ready = false;
        plan = {};
        results.clear();
        Sftp server(cfg, ctl);
        roots(server);
        auto source = rootDir(cfg.source);
        struct stat st{};
        if (fstat(source.n, &st) < 0)
            osError(cfg.source);
        device = st.st_dev;
        inode = st.st_ino;
        Inventory local, remote;
        FileTimes lt, rt;
        scan(source.n, "", cfg.masks, ctl.stop, local, lt);
        server.scan(cfg.target, "", cfg.masks, ctl, remote, rt);
        for (auto &[name, type] : local) {
            if (type != "F")
                continue;
            const auto other = remote.find(name);
            if (other != remote.end() && other->second == "F" && !isTextFile(name) &&
                rt.at(name).sizeKnown && lt.at(name).size != rt.at(name).size)
                continue;
            auto dir = walk(source.n, parent(name));
            type = inspect(dir.n, leaf(name), ctl.stop);
            if (type.size() != 33 || type.front() != 'F')
                fail(name + " — файл изменился при сравнении");
        }
        for (auto &[name, type] : remote) {
            if (type != "F")
                continue;
            auto other = local.find(name);
            if (other != local.end() && other->second == "F")
                continue; // Different known sizes.
            auto path = cfg.target + "/" + name;
            server.parents(parent(path));
            if (server.kind(path) != "F")
                fail(name + " — файл изменился при сравнении");
            type = server.digest(path, ctl);
        }
        plan = makePlan(std::move(local), std::move(remote), lt, rt, directions, ctl);
        results.assign(plan.rows.size(), "Ожидает");
        ready = true;
        size_t createCount = 0, updateCount = 0;
        for (const auto &row : plan.rows) {
            if (row.action == Action::Create ||
                (row.action == Action::Download && row.local.empty()))
                ++createCount;
            else if (row.action == Action::Update || row.action == Action::Download)
                ++updateCount;
        }
        message = "План готов. Строк: " + std::to_string(plan.rows.size()) +
                  " · Новых файлов: " + std::to_string(createCount) +
                  " · К обновлению: " + std::to_string(updateCount);
    }
    void upload(Sftp &server, int source, const Row &row, const S &dest, uint64_t &done, int i,
                sd_progress cb) {
        auto dir = walk(source, parent(row.path));
        auto file = openFile(dir.n, leaf(row.path));
        bool update = row.action == Action::Update;
        if (update && !server.atomicRename)
            fail("Сервер не поддерживает атомарное обновление");
        uuid_t id;
        char name[37];
        uuid_generate_random(id);
        uuid_unparse_lower(id, name);
        S tmp = parent(dest) + "/.syncdesk-" + name + ".part";
        auto handle = server.open(tmp, true);
        bool opened = true, committing = false;
        try {
            Hash hash;
            std::array<char, 32768> buf;
            uint64_t offset = 0;
            while (true) {
                check(ctl.stop);
                auto n = readBlock(file.n, buf.data(), buf.size());
                if (!n)
                    break;
                hash.add(buf.data(), n);
                server.write(handle, offset, S(buf.data(), n));
                done += n;
                offset += n;
                if (cb)
                    cb(i, row.path.c_str(), "Передача", done, plan.bytes);
            }
            server.close(handle);
            opened = false;
            if (hash.finish() != row.local ||
                localInfo(dir.n, leaf(row.path)).modified != row.localInfo.modified)
                fail("Источник изменился после сравнения");
            if (server.digest(tmp, ctl) != row.local)
                fail("Контрольная сумма временного файла не совпала");
            server.parents(parent(dest));
            if (row.localInfo.modified >= 0 && row.localInfo.modified <= UINT32_MAX)
                server.setTime(tmp, row.localInfo.modified);
            FileInfo actual;
            auto current = server.kind(dest, &actual);
            if (current == "F")
                current = server.digest(dest, ctl);
            if (current != row.remote || actual.modified != row.remoteInfo.modified)
                fail("Назначение изменилось после сравнения");
            check(ctl.stop);
            committing = true;
            server.commit(tmp, dest, update);
        } catch (...) {
            if (opened)
                try {
                    server.close(handle);
                } catch (...) {
                }
            try {
                server.remove(tmp);
            } catch (...) {
            }
            if (committing)
                fail("Подтверждение переименования не получено. Повторите сравнение");
            throw;
        }
    }
    void download(Sftp &server, int root, const Row &r, const S &path, uint64_t &done, int i,
                  sd_progress cb) {
        server.parents(parent(path));
        FileInfo actual;
        if (server.kind(path, &actual) != "F" || actual.modified != r.remoteInfo.modified)
            fail("Источник изменился после сравнения");
        auto dir = walk(root, parent(r.path));
        auto name = leaf(r.path);
        uuid_t id;
        char uuid[37];
        uuid_generate_random(id);
        uuid_unparse_lower(id, uuid);
        S tmp = S(".syncdesk-") + uuid + ".part";
        FD fd(openat(dir.n, tmp.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600));
        if (fd.n < 0)
            osError(tmp);
        try {
            auto hash = server.readFile(path, ctl, [&](const S &block) {
                size_t pos = 0;
                while (pos < block.size()) {
                    auto n = ::write(fd.n, block.data() + pos, block.size() - pos);
                    if (n < 0 && errno == EINTR)
                        continue;
                    if (n <= 0)
                        osError(tmp);
                    pos += n;
                }
                done += block.size();
                if (cb)
                    cb(i, r.path.c_str(), "Получение", done, plan.bytes);
            });
            if (hash != r.remote || server.kind(path, &actual) != "F" ||
                actual.modified != r.remoteInfo.modified)
                fail("Источник изменился после сравнения");
            if (inspect(dir.n, tmp, ctl.stop) != r.remote)
                fail("Ошибка проверки временного файла");
            if (r.remoteInfo.modified >= 0) {
                timespec t[2] = {{0, UTIME_OMIT}, {r.remoteInfo.modified, 0}};
                if (futimens(fd.n, t) < 0)
                    osError(tmp);
            }
            if (inspect(dir.n, name, ctl.stop) != r.local ||
                (!r.local.empty() && localInfo(dir.n, name).modified != r.localInfo.modified))
                fail("Назначение изменилось после сравнения");
            check(ctl.stop);
            if (renameatx_np(dir.n, tmp.c_str(), dir.n, name.c_str(),
                             r.local.empty() ? RENAME_EXCL : 0) < 0)
                osError(name);
        } catch (...) {
            unlinkat(dir.n, tmp.c_str(), 0);
            throw;
        }
    }
    // Unequal binary sizes established a difference without preview hashes.
    // Snapshot both contents before transfer so commit checks still cover the transfer window.
    void prepareTransfer(Row &row, Sftp &server, int root, const S &path) {
        if (row.local != "F" || row.remote != "F")
            return;
        auto dir = walk(root, parent(row.path));
        auto name = leaf(row.path);
        auto local = localInfo(dir.n, name);
        bool download = row.action == Action::Download;
        if (local.size != row.localInfo.size || local.modified != row.localInfo.modified)
            fail(download ? "Назначение изменилось после сравнения"
                          : "Источник изменился после сравнения");
        server.parents(parent(path));
        FileInfo remote;
        if (server.kind(path, &remote) != "F" || !remote.sizeKnown ||
            remote.size != row.remoteInfo.size || remote.modified != row.remoteInfo.modified)
            fail(download ? "Источник изменился после сравнения"
                          : "Назначение изменилось после сравнения");
        row.local = inspect(dir.n, name, ctl.stop);
        row.remote = server.digest(path, ctl);
    }
    void execute(sd_progress cb) {
        if (!ready)
            fail("Сначала получите новый план");
        ready = false;
        sent = skipped = conflicts = 0;
        std::set<S> requiredDirs;
        plan.bytes = 0;
        for (const auto &row : plan.rows) {
            if (!row.selected ||
                (row.action != Action::Create && row.action != Action::Update &&
                 row.action != Action::Download && row.action != Action::LocalDirectory &&
                 row.action != Action::Directory))
                continue;
            plan.bytes += row.bytes;
            for (S dir = parent(row.path); !dir.empty(); dir = parent(dir))
                if (!requiredDirs.insert(dir).second)
                    break;
        }
        Sftp server(cfg, ctl);
        roots(server);
        auto source = rootDir(cfg.source);
        struct stat st{};
        if (fstat(source.n, &st) < 0 || st.st_dev != device || st.st_ino != inode)
            fail("Локальная папка изменилась");
        uint64_t done = 0;
        for (int i = 0; i < (int)plan.rows.size(); ++i) {
            auto &r = plan.rows[i];
            auto &result = results[i];
            if (!r.selected &&
                !((r.action == Action::Directory || r.action == Action::LocalDirectory) &&
                  requiredDirs.count(r.path))) {
                result = "Не выбран";
                continue;
            }
            auto dest = cfg.target + "/" + r.path;
            try {
                check(ctl.stop);
                if (cb)
                    cb(i, r.path.c_str(), "Обработка", done, plan.bytes);
                if (r.action == Action::Update || r.action == Action::Download)
                    prepareTransfer(r, server, source.n, dest);
                switch (r.action) {
                case Action::Download:
                    download(server, source.n, r, dest, done, i, cb);
                    ++sent;
                    result = "Получен";
                    break;
                case Action::LocalDirectory: {
                    server.parents(dest);
                    auto dir = walk(source.n, parent(r.path));
                    if (mkdirat(dir.n, leaf(r.path).c_str(), 0700) < 0)
                        osError(r.path);
                    result = "Каталог создан";
                    break;
                }
                case Action::Directory: {
                    auto dir = walk(source.n, r.path);
                    server.parents(parent(dest));
                    server.mkdir(dest);
                    result = "Каталог создан";
                    break;
                }
                case Action::Create:
                case Action::Update:
                    server.parents(parent(dest));
                    upload(server, source.n, r, dest, done, i, cb);
                    ++sent;
                    result = "Передан";
                    break;
                default:
                    if (r.local[0] == 'F' || (r.local.empty() && r.remote[0] == 'F'))
                        ++skipped;
                    if (r.action == Action::Conflict || r.action == Action::TimeConflict ||
                        r.action == Action::Blocked)
                        ++conflicts;
                    result = (r.action == Action::Conflict || r.action == Action::TimeConflict ||
                              r.action == Action::Blocked)
                                 ? "Конфликт"
                                 : "Сохранён";
                }
                if (cb)
                    cb(i, r.path.c_str(), result.c_str(), done, plan.bytes);
            } catch (const std::exception &e) {
                result = ctl.stop ? "Отменено" : "Ошибка";
                fail(r.path + " — " + e.what());
            }
        }
        message = summary() + " · Ошибок: 0";
    }
};
} // namespace syncfs17
using namespace syncfs17;
static Job &job(void *p) {
    return *static_cast<Job *>(p);
}
extern "C" {
void *sd_new(const char *l, const char *r, const char *h, const char *u, const char *p,
             const char *m) {
    try {
        auto j = std::make_unique<Job>();
        j->cfg = {l, r, h, u, p, {}};
        std::istringstream input(m);
        S mask;
        while (std::getline(input, mask, ';'))
            if (!mask.empty())
                j->cfg.masks.push_back(mask);
        return j.release();
    } catch (...) {
        return nullptr;
    }
}
void sd_free(void *p) {
    delete static_cast<Job *>(p);
}
void sd_cancel(void *p) {
    job(p).ctl.cancel();
}
int sd_probe(void *p) {
    auto &j = job(p);
    try {
        Sftp s(j.cfg, j.ctl);
        s.parents(j.cfg.target);
        j.message = "SFTP доступен. Папка найдена";
        return 0;
    } catch (const std::exception &e) {
        j.message = e.what();
        return -1;
    }
}
int sd_list_folders(void *p) {
    auto &j = job(p);
    j.folders.clear();
    try {
        Sftp server(j.cfg, j.ctl);
        const auto &dir = j.cfg.target;
        if (fs::path(dir).lexically_normal().string() != dir)
            fail("Недопустимый путь папки");
        server.parents(dir);
        server.list(dir, j.ctl, [&](const S &name, const S &type) {
            if (type == "D" ||
                (type == "X" && server.kind((dir == "/" ? dir : dir + "/") + name) == "D"))
                j.folders.push_back(name);
        });
        std::sort(j.folders.begin(), j.folders.end());
        return static_cast<int>(j.folders.size());
    } catch (const std::exception &e) {
        j.message = e.what();
        return -1;
    }
}
const char *sd_folder(void *p, int i) {
    const auto &folders = job(p).folders;
    return i >= 0 && static_cast<size_t>(i) < folders.size() ? folders[i].c_str() : "";
}
int sd_compare(void *p) {
    return sd_compare_directions(p, 1);
}
int sd_compare_directions(void *p, int directions) {
    auto &j = job(p);
    try {
        j.ready = false;
        if (directions < 1 || directions > 3)
            fail("Выберите направление");
        j.directions = directions;
        j.compare();
        return 0;
    } catch (const std::exception &e) {
        j.message = e.what();
        return -1;
    }
}
int sd_set_selected(void *p, int index, int selected) {
    auto &j = job(p);
    if (!j.ready || index < 0 || static_cast<size_t>(index) >= j.plan.rows.size())
        return -1;
    auto &row = j.plan.rows[index];
    if (row.action != Action::Create && row.action != Action::Update &&
        row.action != Action::Download && row.action != Action::LocalDirectory &&
        row.action != Action::Directory)
        return -1;
    row.selected = selected != 0;
    return 0;
}
int sd_execute(void *p, sd_progress cb) {
    auto &j = job(p);
    try {
        j.execute(cb);
        return 0;
    } catch (const std::exception &e) {
        j.message = j.summary() + (j.ctl.stop ? " · Отмена: " : " · Ошибок: 1 · ") + e.what();
        return -1;
    }
}
int sd_count(void *p) {
    return (int)job(p).plan.rows.size();
}
const char *sd_path(void *p, int i) {
    return i >= 0 && i < sd_count(p) ? job(p).plan.rows[i].path.c_str() : "";
}
const char *sd_action(void *p, int i) {
    return i >= 0 && i < sd_count(p) ? label(job(p).plan.rows[i].action) : "";
}
const char *sd_result(void *p, int i) {
    return i >= 0 && static_cast<size_t>(i) < job(p).results.size() ? job(p).results[i].c_str()
                                                                    : "";
}
const char *sd_message(void *p) {
    return job(p).message.c_str();
}
}
