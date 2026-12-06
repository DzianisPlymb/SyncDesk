#pragma once
#include "channel.hpp"
namespace syncfs17 {
enum class Action {
    Create,
    Update,
    Directory,
    Same,
    Keep,
    LocalOnly,
    Download,
    LocalDirectory,
    TimeConflict,
    Newer,
    Ignore,
    Conflict,
    Blocked
};
inline const char *label(Action a) {
    switch (a) {
    case Action::Create:
        return "Создать файл";
    case Action::Update:
        return "Обновить";
    case Action::Directory:
        return "Создать каталог";
    case Action::Download:
        return "Скачать на Mac";
    case Action::LocalDirectory:
        return "Каталог на Mac";
    case Action::LocalOnly:
        return "Только на Mac";
    case Action::TimeConflict:
        return "Конфликт времени";
    case Action::Newer:
        return "Приёмник новее";
    case Action::Same:
        return "Пропустить";
    case Action::Keep:
        return "Только на ПК";
    case Action::Ignore:
        return "Ссылка / спецфайл";
    case Action::Conflict:
        return "Конфликт типов";
    case Action::Blocked:
        return "Конфликт выше";
    }
    return "";
}
struct Row {
    S path, local, remote;
    Action action;
    uint64_t bytes;
    FileInfo localInfo, remoteInfo;
    bool selected = true;
};
struct Plan {

    std::vector<Row> rows;
    uint64_t bytes = 0;
};
inline Plan makePlan(Inventory local, Inventory remote, FileTimes &lt, FileTimes &rt,
                     int directions, Control &ctl) {
    std::set<S> names, blocked;
    for (auto &e : local)
        names.insert(e.first);
    for (auto &e : remote)
        names.insert(e.first);
    Plan plan;
    for (auto &name : names) {
        check(ctl.stop);
        S l = local[name], r = remote[name];
        Action a;
        if (blocked.count(parent(name)))
            a = Action::Blocked;
        else if (!l.empty() && !r.empty() && l.front() != r.front())
            a = Action::Conflict;
        else if (l == "L" || l == "X" || r == "L" || r == "X")
            a = Action::Ignore;
        else if (l == r && l != "F")
            a = Action::Same;
        else if (r.empty())
            a = !(directions & 1) ? Action::LocalOnly
                : l == "D"        ? Action::Directory
                                  : Action::Create;
        else if (l.empty())
            a = !(directions & 2) ? Action::Keep
                : r == "D"        ? Action::LocalDirectory
                                  : Action::Download;
        else if (lt.at(name).modified < 0 || rt.at(name).modified < 0 ||
                 lt.at(name).modified == rt.at(name).modified)
            a = Action::TimeConflict;
        else if (lt.at(name).modified > rt.at(name).modified)
            a = directions & 1 ? Action::Update : Action::Newer;
        else
            a = directions & 2 ? Action::Download : Action::Newer;
        if (a == Action::Conflict || a == Action::Blocked)
            blocked.insert(name);
        uint64_t bytes = 0;
        if (a == Action::Create || a == Action::Update)
            bytes = lt.at(name).size;
        if (a == Action::Download)
            bytes = rt.at(name).size;
        plan.rows.push_back({name, l, r, a, bytes, lt[name], rt[name]});
        plan.bytes += bytes;
    }
    return plan;
}
} // namespace syncfs17
