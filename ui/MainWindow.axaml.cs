using System.Diagnostics;
using Avalonia.Controls;
using Avalonia.Interactivity;
using Avalonia.Platform.Storage;
using Avalonia.Threading;

namespace SyncDesk;

public partial class MainWindow : Window
{
    private readonly Profiles profiles;
    private readonly Profile startupSettings;
    private readonly SyncHistory history;
    private readonly string logDirectory;
    private IntPtr context;
    private bool busy, ready;
    private sealed record Entry(string Path, string Action, string Result, bool Preview)
    {
        public bool CanSelect => Preview && Action is ("Создать файл" or "Обновить" or "Создать каталог" or "Каталог на Mac" or "Скачать на Mac");
        public bool Selected { get; set; } = true;
    }
    private record Frame(string Path, string Status, ulong Done, ulong Total);
    private Entry[] entries = [];
    private Frame? latest;
    private readonly Stopwatch transferClock = new();
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(90) };

    public MainWindow() : this(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile),
        "Library", "Application Support", "SyncDesk"))
    {
    }

    public MainWindow(string storageDirectory)
    {
        profiles = new Profiles(Path.Combine(storageDirectory, "profiles.json"));
        history = new SyncHistory(Path.Combine(storageDirectory, "history"));
        logDirectory = Path.Combine(storageDirectory, "logs");
        InitializeComponent();
        SendFiles.IsCheckedChanged += DirectionChanged;
        ReceiveFiles.IsCheckedChanged += DirectionChanged;
        RowFilter.SelectionChanged += (_, _) => ApplyRowFilter();
        User.Text = Environment.UserName;
        Local.Text = Environment.GetEnvironmentVariable("SYNCDESK_LOCAL");
        Remote.Text = Environment.GetEnvironmentVariable("SYNCDESK_REMOTE");
        Port.Text = Environment.GetEnvironmentVariable("SYNCDESK_PORT") ?? "22";
        startupSettings = Fields();
        foreach (var field in new[] { Host, Port, User, Local, Remote, Masks })
            field.TextChanged += (_, _) => { if (!busy && ready) ResetPlan(); };
        timer.Tick += (_, _) => RenderProgress();
        try
        {
            Saved.ItemsSource = profiles.Read();
        }
        catch (Exception ex)
        {
            Status.Text = "Ошибка чтения профилей: " + ex.Message;
        }
        Closing += (_, e) =>
        {
            if (busy)
            {
                e.Cancel = true;
                RequestCancel();
            }
            else
                Release();
        };
    }

    private void Release()
    {
        if (context != IntPtr.Zero)
            Native.sd_free(context);
        context = IntPtr.Zero;
    }

    private void SetEntries(Entry[] rows)
    {
        entries = rows;
        ApplyRowFilter();
    }

    private void ApplyRowFilter()
    {
        Table.ItemsSource = (RowFilter.SelectedItem as ComboBoxItem)?.Content switch
        {
            "К передаче" => entries.Where(row => row.Action is "Создать файл" or "Обновить" or "Скачать на Mac").ToArray(),
            "Ошибки" => entries.Where(row => row.Result == "Ошибка" ||
                row.Action is "Конфликт типов" or "Конфликт выше" or "Конфликт времени").ToArray(),
            _ => entries
        };
    }

    private void ResetPlan()
    {
        ready = Run.IsEnabled = DiscardPlan.IsEnabled = false;
        SetEntries([]);
        Status.Text = "Параметры изменены. Повторите сравнение.";
        Release();
    }

    private async void Pick(object? sender, RoutedEventArgs e)
    {
        var folders = await StorageProvider.OpenFolderPickerAsync(new()
        {
            Title = "Исходная папка"
        });
        if (folders.Count > 0)
            Local.Text = folders[0].TryGetLocalPath();
    }

    private async void PickRemote(object? sender, RoutedEventArgs e)
    {
        var folder = await new RemoteFolderWindow { Connection = Fields() }.ShowDialog<string?>(this);
        if (folder != null)
            Remote.Text = folder;
    }

    private int Directions => (SendFiles.IsChecked == true ? 1 : 0) | (ReceiveFiles.IsChecked == true ? 2 : 0);

    private void DirectionChanged(object? sender, RoutedEventArgs e)
    {
        ResetPlan();
        Compare.IsEnabled = Directions != 0;
        if (Directions == 0)
            Status.Text = "Выберите направление синхронизации";
    }

    private Profile Fields() => new(ProfileName.Text?.Trim() ?? "", Host.Text?.Trim() ?? "",
        User.Text?.Trim() ?? "", Port.Text?.Trim() ?? "", Local.Text ?? "", Remote.Text ?? "", Masks.Text ?? "", Directions);

    private void SaveProfile(object? sender, RoutedEventArgs e)
    {
        try
        {
            var p = Fields();
            if (p.Name.Length == 0)
                throw new Exception("Введите имя профиля");
            profiles.Save(p);
            Saved.ItemsSource = profiles.Read();
            Saved.SelectedItem = p;
            Status.Text = "Профиль сохранён";
        }
        catch (Exception ex)
        {
            Status.Text = ex.Message;
        }
    }

    private void RenameProfile(object? sender, RoutedEventArgs e) =>
        ChangeProfile(p => profiles.Rename(p, ProfileName.Text ?? ""), "Профиль переименован");

    private void DuplicateProfile(object? sender, RoutedEventArgs e) =>
        ChangeProfile(profiles.Duplicate, "Копия профиля создана");

    private void AskDeleteProfile(object? sender, RoutedEventArgs e)
    {
        if (Saved.SelectedItem is not Profile p)
            return;
        DeleteQuestion.Text = $"Удалить профиль «{p.Name}»?";
        DeletePrompt.IsVisible = true;
        ProfileActions.IsVisible = false;
    }

    private void CancelDeleteProfile(object? sender, RoutedEventArgs e) => HideDeletePrompt();

    private void HideDeletePrompt()
    {
        DeletePrompt.IsVisible = false;
        ProfileActions.IsVisible = true;
    }

    private void DeleteProfile(object? sender, RoutedEventArgs e)
    {
        if (DeletePrompt.IsVisible)
            ChangeProfile(p => { profiles.Delete(p); return null; }, "Профиль удалён");
    }

    private void ChangeProfile(Func<Profile, Profile?> change, string message)
    {
        if (Saved.SelectedItem is not Profile selected)
            return;
        try
        {
            var updated = change(selected);
            Saved.ItemsSource = profiles.Read();
            Saved.SelectedItem = updated;
            if (updated == null)
                RestoreStartupSettings();
            Status.Text = message;
        }
        catch (Exception ex)
        {
            Status.Text = ex.Message;
        }
        HideDeletePrompt();
    }

    private void LoadProfile(object? sender, SelectionChangedEventArgs e)
    {
        HideDeletePrompt();
        ProfileActions.IsEnabled = Saved.SelectedItem is Profile;
        if (Saved.SelectedItem is not Profile p)
            return;
        ResetPlan();
        ApplySettings(p);
    }

    private void RestoreStartupSettings()
    {
        Saved.SelectedIndex = -1;
        HideDeletePrompt();
        ResetPlan();
        ApplySettings(startupSettings);
    }

    private void RestoreStartupClick(object? sender, RoutedEventArgs e)
    {
        RestoreStartupSettings();
        Status.Text = "Исходные настройки восстановлены. Нажмите «Сравнить».";
    }

    private void DiscardPlanClick(object? sender, RoutedEventArgs e)
    {
        ResetPlan();
        Status.Text = "План сброшен. Для нового плана нажмите «Сравнить».";
    }

    private void ApplySettings(Profile p)
    {
        ProfileName.Text = p.Name;
        Host.Text = p.Host;
        Port.Text = p.Port;
        User.Text = p.User;
        Local.Text = p.Local;
        Remote.Text = p.Remote;
        Masks.Text = p.Masks;
        SendFiles.IsChecked = (p.Directions & 1) != 0;
        ReceiveFiles.IsChecked = (p.Directions & 2) != 0;
    }

    private void ProbeClick(object? sender, RoutedEventArgs e) => Start("probe");

    private void CompareClick(object? sender, RoutedEventArgs e) => Start("compare");

    private void RunClick(object? sender, RoutedEventArgs e) => Start("run");

    private void CancelClick(object? sender, RoutedEventArgs e) => RequestCancel();

    private void OpenLogs(object? sender, RoutedEventArgs e)
    {
        try
        {
            Directory.CreateDirectory(logDirectory);
            Process.Start(new ProcessStartInfo("/usr/bin/open") { ArgumentList = { logDirectory } });
        }
        catch (Exception ex)
        {
            Status.Text = "Не удалось открыть папку журналов: " + ex.Message;
        }
    }

    private void ToggleHistory(object? sender, RoutedEventArgs e)
    {
        HistoryPanel.IsVisible = !HistoryPanel.IsVisible;
        PlanPanel.IsVisible = !HistoryPanel.IsVisible;
        HistoryButton.Content = HistoryPanel.IsVisible ? "К таблице" : "История синхронизаций";
        if (HistoryPanel.IsVisible)
            RefreshHistory();
    }

    private void RefreshHistory()
    {
        try
        {
            var runs = history.Read();
            HistoryList.ItemsSource = runs;
            HistoryNote.Text = runs.Length == 0 ? "История пока пуста" : "";
        }
        catch (Exception ex)
        {
            HistoryNote.Text = "Ошибка чтения истории: " + ex.Message;
        }
    }

    private void RequestCancel()
    {
        if (context != IntPtr.Zero)
            Native.sd_cancel(context);
        Cancel.IsEnabled = false;
        Status.Text = "Завершение текущего блока…";
    }

    private void RenderProgress()
    {
        var f = Volatile.Read(ref latest);
        if (f == null)
            return;
        Current.Text = $"{f.Status} · {f.Path}   {f.Done:N0} / {f.Total:N0} байт";
        Estimate.Text = TransferEstimate.Format(f.Done, f.Total, transferClock.Elapsed);
        Estimate.IsVisible = Estimate.Text.Length > 0;
        Bar.Value = f.Total == 0 ? 0 : 100d * f.Done / f.Total;
    }

    private async void Start(string operation)
    {
        if (busy || (operation == "run" && !ready))
            return;
        var started = DateTimeOffset.Now;
        var profile = Fields();
        string? logPath = null;
        string? logError = null;
        Entry[] logRows = [];
        try
        {
            logPath = OperationLog.Start(logDirectory, started, operation, profile);
        }
        catch (Exception ex)
        {
            logError = ex.Message;
        }
        busy = true;
        Settings.IsEnabled = Compare.IsEnabled = Probe.IsEnabled = Run.IsEnabled = false;
        Cancel.IsEnabled = true;
        DiscardPlan.IsEnabled = false;
        ready = false;
        Bar.Value = 0;
        Current.Text = "";
        Bar.IsIndeterminate = operation != "run";
        try
        {
            if (operation != "run")
            {
                Release();
                SetEntries([]);
                context = Native.sd_new(profile.Local, profile.Remote, profile.Host, profile.User, profile.Port, profile.Masks);
                if (context == IntPtr.Zero)
                    throw new Exception("Не удалось создать контекст");
            }
            Status.Text = operation switch
            {
                "probe" => "Проверка SFTP…",
                "compare" => "Чтение каталогов и сравнение файлов (MD5)…",
                _ => "Выполнение просмотренного плана…"
            };
            if (operation == "run")
            {
                Table.IsEnabled = false;
                for (int i = 0; i < entries.Length; i++)
                {
                    if (entries[i].CanSelect && !entries[i].Selected && Native.sd_set_selected(context, i, 0) != 0)
                        throw new InvalidOperationException("План устарел. Повторите сравнение.");
                }
                transferClock.Restart();
                timer.Start();
            }
            int rc = await Task.Run(() => operation switch
            {
                "probe" => Native.sd_probe(context),
                "compare" => Native.sd_compare_directions(context, profile.Directions),
                _ => Native.sd_execute(context, (_, path, state, done, total) =>
                    Interlocked.Exchange(ref latest, new(Native.Text(path), Native.Text(state), done, total)))
            });
            RenderProgress();
            Status.Text = Native.Text(Native.sd_message(context));
            if (operation == "run" || (operation == "compare" && rc == 0))
            {
                SetEntries(Enumerable.Range(0, Native.sd_count(context)).Select(i =>
                    new Entry(Native.Text(Native.sd_path(context, i)), Native.Text(Native.sd_action(context, i)),
                              Native.Text(Native.sd_result(context, i)), operation == "compare")).ToArray());
                logRows = entries;
            }
            ready = operation == "compare" && rc == 0;
            if (operation == "run" && rc == 0)
                Bar.Value = 100;
        }
        catch (Exception ex)
        {
            Status.Text = ex.Message;
        }
        finally
        {
            if (logPath != null)
            {
                try
                {
                    using var writer = File.AppendText(logPath);
                    foreach (var row in logRows)
                        writer.WriteLine($"{OperationLog.Line(row.Path)}\t{row.Action}\t{row.Result}");
                    writer.WriteLine($"Итог: {OperationLog.Line(Status.Text ?? "")}");
                    writer.WriteLine($"Завершение: {DateTimeOffset.Now:O}");
                }
                catch (Exception ex)
                {
                    logError = ex.Message;
                }
            }
            if (operation == "run")
            {
                var run = new SyncRun(started, profile.Name.Length == 0 ? "Без профиля" : profile.Name,
                    profile.Local, $"{profile.User}@{profile.Host}:{profile.Port} {profile.Remote}", Status.Text ?? "");
                try
                {
                    history.Save(run);
                    if (HistoryPanel.IsVisible)
                        RefreshHistory();
                }
                catch (Exception ex)
                {
                    Status.Text += " · Ошибка записи истории: " + ex.Message;
                }
            }
            if (logError != null)
                Status.Text += " · Ошибка записи журнала: " + logError;
            Table.IsEnabled = true;
            timer.Stop();
            transferClock.Reset();
            Interlocked.Exchange(ref latest, null);
            Estimate.IsVisible = false;
            Estimate.Text = "";

            busy = false;
            Bar.IsIndeterminate = Cancel.IsEnabled = false;
            Settings.IsEnabled = Compare.IsEnabled = Probe.IsEnabled = true;
            Compare.IsEnabled = Directions != 0;
            Run.IsEnabled = ready;
            DiscardPlan.IsEnabled = ready || entries.Length > 0;
            if (!ready)
                Release();
        }
    }
}
