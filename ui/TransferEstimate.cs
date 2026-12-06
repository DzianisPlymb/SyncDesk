namespace SyncDesk;

public static class TransferEstimate
{
    public static string Format(ulong transferred, ulong total, TimeSpan elapsed)
    {
        if (total == 0)
            return "";
        if (transferred == 0 || elapsed.TotalSeconds <= 0)
            return "Оценка скорости…";

        double rate = transferred / elapsed.TotalSeconds;
        string speed = rate switch
        {
            >= 1048576 => $"{rate / 1048576:N1} МиБ/с",
            >= 1024 => $"{rate / 1024:N1} КиБ/с",
            _ => $"{rate:N1} Б/с"
        };

        string summary = $"Средняя скорость {speed}";
        if (transferred >= total)
            return summary;

        double seconds = Math.Ceiling((total - transferred) / rate);
        string remaining = seconds switch
        {
            < 60 => $"{seconds:0} с",
            < 3600 => $"{Math.Floor(seconds / 60):0} мин {seconds % 60:0} с",
            _ => $"{Math.Floor(seconds / 3600):0} ч {Math.Floor(seconds % 3600 / 60):0} мин"
        };
        return $"{summary} · До конца передачи ≈ {remaining}";
    }
}
