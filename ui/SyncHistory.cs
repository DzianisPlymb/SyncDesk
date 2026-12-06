using System.Text.Json;

namespace SyncDesk;

public sealed record SyncRun(DateTimeOffset Started, string ProfileName, string Source, string Destination, string Result)
{
    public string Heading => $"{Started.ToLocalTime():dd.MM.yyyy HH:mm:ss} · {ProfileName}";
}

public sealed class SyncHistory(string directory)
{
    public SyncRun[] Read()
    {
        if (!Directory.Exists(directory))
            return [];

        return Directory.EnumerateFiles(directory, "*.json")
            .Select(path => JsonSerializer.Deserialize<SyncRun>(File.ReadAllText(path))
                ?? throw new InvalidDataException("Пустая запись истории"))
            .OrderByDescending(run => run.Started)
            .ToArray();
    }

    public void Save(SyncRun run)
    {
        Directory.CreateDirectory(directory);
        string path = Path.Combine(directory, $"{Guid.NewGuid()}.json");
        string temporary = path + ".tmp";
        try
        {
            File.WriteAllText(temporary, JsonSerializer.Serialize(run));
            File.Move(temporary, path);
        }
        finally
        {
            File.Delete(temporary);
        }
    }
}
