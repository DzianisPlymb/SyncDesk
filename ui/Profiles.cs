using System.Text.Json;

namespace SyncDesk;

public sealed record Profile(string Name, string Host, string User, string Port, string Local, string Remote, string Masks, int Directions = 1)
{
    public override string ToString() => Name;
}

public sealed class Profiles(string file)
{
    public List<Profile> Read() => File.Exists(file)
        ? JsonSerializer.Deserialize<List<Profile>>(File.ReadAllText(file)) ?? []
        : [];

    public void Save(Profile profile) => Update(items =>
    {
        items.RemoveAll(p => p.Name == profile.Name);
        items.Add(profile);
        return profile;
    });

    public Profile Rename(Profile selected, string name) => Update(items =>
    {
        name = name.Trim();
        if (name.Length == 0)
            throw new InvalidOperationException("Введите новое имя профиля");
        int index = Find(items, selected);
        if (name != selected.Name && items.Any(p => p.Name == name))
            throw new InvalidOperationException("Это имя уже занято");
        return items[index] = items[index] with { Name = name };
    });

    public Profile Duplicate(Profile selected) => Update(items =>
    {
        var original = items[Find(items, selected)];
        string prefix = original.Name + " — копия";
        string name = prefix;
        for (int number = 2; items.Any(p => p.Name == name); number++)
            name = $"{prefix} {number}";
        var copy = original with { Name = name };
        items.Add(copy);
        return copy;
    });

    public void Delete(Profile selected) => Update(items =>
    {
        items.RemoveAt(Find(items, selected));
        return selected;
    });

    private static int Find(List<Profile> items, Profile selected)
    {
        int index = items.IndexOf(selected);
        return index >= 0 ? index : throw new InvalidOperationException(
            "Профиль изменён или удалён. Выберите его заново.");
    }

    private Profile Update(Func<List<Profile>, Profile> change)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(file)!);
        using var writeLock = new FileStream(file + ".lock", FileMode.OpenOrCreate,
            FileAccess.Write, FileShare.None);
        var items = Read();
        var result = change(items);
        string temporary = file + "." + Guid.NewGuid() + ".tmp";
        try
        {
            File.WriteAllText(temporary, JsonSerializer.Serialize(items));
            File.Move(temporary, file, true);
            return result;
        }
        finally
        {
            File.Delete(temporary);
        }
    }
}
