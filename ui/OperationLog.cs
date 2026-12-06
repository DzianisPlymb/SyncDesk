namespace SyncDesk;

internal static class OperationLog
{
    public static string Start(string directory, DateTimeOffset started, string operation, Profile profile)
    {
        Directory.CreateDirectory(directory);
        string path = Path.Combine(directory, $"{started:yyyy-MM-dd_HH-mm-ss-fff}_{operation}_{Guid.NewGuid():N}.log");
        string direction = profile.Directions switch
        {
            1 => "Mac → сервер",
            2 => "Сервер → Mac",
            3 => "В обе стороны",
            _ => "Не выбрано"
        };
        File.WriteAllLines(path, [
            $"Начало: {started:O}",
            $"Операция: {operation}",
            $"Профиль: {Line(profile.Name)}",
            $"Mac: {Line(profile.Local)}",
            $"Сервер: {Line(profile.User)}@{Line(profile.Host)}:{Line(profile.Port)} {Line(profile.Remote)}",
            $"Направление: {direction}"
        ]);
        return path;
    }

    public static string Line(string text) =>
        text.Replace("\\", "\\\\").Replace("\r", "\\r").Replace("\n", "\\n").Replace("\t", "\\t");
}
