using Avalonia;
using Avalonia.Controls;
using Avalonia.Headless;
using Avalonia.Interactivity;
using Avalonia.Threading;
using Avalonia.VisualTree;
using System.Runtime.InteropServices;
using SyncDesk;

class WindowCheck
{
    [STAThread]
    static void Main(string[] args)
    {
        var estimate = TransferEstimate.Format(1024, 4096, TimeSpan.FromSeconds(1));
        if (!estimate.Contains("КиБ/с") || !estimate.EndsWith("≈ 3 с")
            || TransferEstimate.Format(0, 0, TimeSpan.Zero) != ""
            || TransferEstimate.Format(4096, 4096, TimeSpan.FromSeconds(1)).Contains("≈"))
            throw new Exception("Оценка скорости и оставшегося времени");

        var testLib = NativeLibrary.Load(Path.GetFullPath(args[0]));
        NativeLibrary.SetDllImportResolver(typeof(App).Assembly, (name, _, _) => name == "syncdesk" ? testLib : 0);
        var builder = AppBuilder.Configure<App>();
        if (args.Contains("--desktop"))
            builder.UsePlatformDetect();
        else
            builder.UseHeadless(new());
        builder.SetupWithoutStarting();
        string root = Directory.CreateTempSubdirectory("syncdesk-window-").FullName;
        try
        {
            var local = Directory.CreateDirectory(Path.Combine(root, "source")).FullName;
            var remote = Directory.CreateDirectory(Path.Combine(root, "target")).FullName;
            // macOS exposes /var as a symlink; the application requires physical roots.
            local = Physical(local);
            remote = Physical(remote);
            File.WriteAllText(Path.Combine(local, "hello"), "hello");
            File.WriteAllText(Path.Combine(local, "omit.tmp"), "skip");
            string store = Path.Combine(root, "profiles.json");
            var p = new Profile("пара", "localhost", Environment.UserName, "22", local, remote, "*.tmp");
            new Profiles(store).Save(p);
            new Profiles(store).Save(p with
            {
                Port = "2222"
            });
            if (new Profiles(store).Read().Single() != p with
            {
                Port = "2222"
            })
                throw new Exception("Профиль");
            Environment.SetEnvironmentVariable("SYNCDESK_LOCAL", local);
            Environment.SetEnvironmentVariable("SYNCDESK_REMOTE", remote);
            Environment.SetEnvironmentVariable("SYNCDESK_PORT", "54321");
            var w = new MainWindow(root);
            w.Show();
            var saved = T<ComboBox>("Saved");
            saved.SelectedIndex = 0;
            var original = (Profile)saved.SelectedItem!;
            Click("Compare");
            Wait();
            Click("RestoreStartup");
            if (T<TextBox>("Port").Text != "54321" || T<TextBox>("Local").Text != local ||
                T<TextBox>("Remote").Text != remote || saved.SelectedItem != null ||
                T<Button>("Run").IsEnabled || T<ListBox>("Table").ItemCount != 0)
                throw new Exception("Возврат к настройкам запуска");
            saved.SelectedIndex = 0;
            Click("Duplicate");
            var copy = (Profile)saved.SelectedItem!;
            if (copy.Name == original.Name || copy with { Name = original.Name } != original)
                throw new Exception("Дублирование профиля");
            T<TextBox>("ProfileName").Text = original.Name;
            Click("Rename");
            if (new Profiles(store).Read().Count != 2 || !T<TextBlock>("Status").Text!.Contains("занято"))
                throw new Exception("Проверка имени профиля");
            T<TextBox>("ProfileName").Text = "Новое имя";
            Click("Rename");
            if (new Profiles(store).Read().Last() != copy with { Name = "Новое имя" })
                throw new Exception("Переименование профиля");
            Click("Delete");
            Click("KeepProfile");
            if (new Profiles(store).Read().Count != 2)
                throw new Exception("Отмена удаления профиля");
            Click("Delete");
            Click("ConfirmDelete");
            if (new Profiles(store).Read().Single() != original || saved.SelectedItem != null || T<TextBox>("Port").Text != "54321")
                throw new Exception("Удаление профиля");
            T<TextBox>("Local").Text = local;
            T<TextBox>("Remote").Text = remote;
            var child = Directory.CreateDirectory(Path.Combine(remote, "Папка с пробелом"));
            Click("BrowseRemote");
            var picker = w.OwnedWindows.OfType<RemoteFolderWindow>().Single();
            var folderList = picker.FindControl<ListBox>("Folders")!;
            var deadline = DateTime.UtcNow.AddSeconds(15);
            while (folderList.ItemCount == 0 && DateTime.UtcNow < deadline)
            {
                Dispatcher.UIThread.RunJobs();
                Thread.Sleep(5);
            }
            folderList.SelectedItem = child.Name;
            picker.FindControl<Button>("Enter")!.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            var choose = picker.FindControl<Button>("Choose")!;
            while (!choose.IsEnabled && DateTime.UtcNow < deadline)
            {
                Dispatcher.UIThread.RunJobs();
                Thread.Sleep(5);
            }
            if (!choose.IsEnabled)
                throw new Exception("Не удалось открыть вложенную папку SFTP");
            choose.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Dispatcher.UIThread.RunJobs();
            if (T<TextBox>("Remote").Text != child.FullName)
                throw new Exception("Выбор папки на сервере");
            child.Delete();
            T<TextBox>("Remote").Text = remote;
            Dispatcher.UIThread.RunJobs();
            Click("Compare");
            Wait();
            if (!T<Button>("Run").IsEnabled || Directory.GetFiles(remote).Length != 0 || T<ListBox>("Table").ItemCount != 1)
                throw new Exception("Предпросмотр: " + T<TextBlock>("Status").Text);
            Click("DiscardPlan");
            if (T<Button>("Run").IsEnabled || T<ListBox>("Table").ItemCount != 0 || !File.Exists(Path.Combine(local, "hello")))
                throw new Exception("Сброс плана");
            Click("Compare");
            Wait();
            T<TextBox>("Masks").Text = "*.tmp;.DS_Store";
            Dispatcher.UIThread.RunJobs();
            if (T<Button>("Run").IsEnabled)
                throw new Exception("Изменение полей не сбросило план");
            Click("Compare");
            Wait();
            var filter = T<ComboBox>("RowFilter");
            var table = T<ListBox>("Table");
            filter.SelectedIndex = 1;
            if (table.ItemCount != 1)
                throw new Exception("Файл для передачи скрыт");
            filter.SelectedIndex = 2;
            if (table.ItemCount != 0 || !T<Button>("Run").IsEnabled)
                throw new Exception("Фильтр изменил план");
            Click("Run");
            Wait();
            if (T<Button>("Run").IsEnabled || File.ReadAllText(Path.Combine(remote, "hello")) != "hello"
                || File.Exists(Path.Combine(remote, "omit.tmp")))
                throw new Exception("Передача");
            filter.SelectedIndex = 0;
            if (table.ItemCount != 1)
                throw new Exception("Результаты передачи потеряны");
            File.WriteAllText(Path.Combine(local, "hello"), "updated");
            File.SetLastWriteTimeUtc(Path.Combine(local, "hello"), DateTime.UtcNow.AddMinutes(1));
            Click("Compare");
            Wait();
            File.WriteAllText(Path.Combine(local, "hello"), "stale");
            filter.SelectedIndex = 2;
            Click("Run");
            Wait();
            if (table.ItemCount != 1 || File.ReadAllText(Path.Combine(remote, "hello")) != "hello")
                throw new Exception("Ошибка передачи не отображена");
            Console.WriteLine("PASS: окно, инвалидирование плана, P/Invoke, таблица, фильтр, сохранение и загрузка профиля");
            w.Close();
            w = new MainWindow(root);
            w.Show();
            Click("HistoryButton");
            var runs = T<ListBox>("HistoryList").Items.OfType<SyncRun>().ToArray();
            if (runs.Length != 2 || !runs[0].Result.Contains("Источник изменился")
                || !runs[1].Result.Contains("Передано файлов: 1"))
                throw new Exception("История синхронизаций");
            Click("HistoryButton");
            if (!T<Grid>("PlanPanel").IsVisible)
                throw new Exception("Возврат к плану");
            var nested = Directory.CreateDirectory(Path.Combine(local, "nested")).FullName;
            File.WriteAllText(Path.Combine(nested, "take"), "yes");
            File.WriteAllText(Path.Combine(nested, "leave"), "no");
            T<TextBox>("Local").Text = local;
            T<TextBox>("Remote").Text = remote;
            Click("Compare");
            Wait();
            w.UpdateLayout();
            var checkboxes = T<ListBox>("Table").GetVisualDescendants().OfType<CheckBox>()
                .Where(box => box.IsVisible).ToDictionary(box => Avalonia.Automation.AutomationProperties.GetName(box)!);
            checkboxes["nested"].IsChecked = false;
            checkboxes["nested/leave"].IsChecked = false;
            T<ComboBox>("RowFilter").SelectedIndex = 2;
            Click("Run");
            Wait();
            if (!File.Exists(Path.Combine(remote, "nested/take")) || File.Exists(Path.Combine(remote, "nested/leave")))
                throw new Exception("Выбор файлов или создание родительского каталога");
            T<CheckBox>("SendFiles").IsChecked = false;
            if (T<Button>("Compare").IsEnabled)
                throw new Exception("Нет направления");
            T<CheckBox>("ReceiveFiles").IsChecked = true;
            File.WriteAllText(Path.Combine(remote, "from-server.txt"), "server");
            Click("Compare");
            Wait();
            T<CheckBox>("SendFiles").IsChecked = true;
            if (T<Button>("Run").IsEnabled)
                throw new Exception("Смена направления не сбросила план");
            Click("Compare");
            Wait();
            Click("Run");
            Wait();
            if (File.ReadAllText(Path.Combine(local, "from-server.txt")) != "server" ||
                !File.Exists(Path.Combine(remote, "nested/leave")))
                throw new Exception("Двусторонняя передача");
            Click("Probe");
            Wait();
            var logs = Directory.GetFiles(Path.Combine(root, "logs"), "*.log").Select(File.ReadAllText).ToArray();
            if (!logs.Any(text => text.Contains("Операция: probe") && text.Contains("SFTP доступен"))
                || !logs.Any(text => text.Contains("Операция: compare") && text.Contains("План готов"))
                || !logs.Any(text => text.Contains("Операция: run") && text.Contains("Источник изменился"))
                || !logs.Any(text => text.Contains("nested/leave\tСоздать файл\tНе выбран"))
                || !logs.Any(text => text.Contains("from-server.txt\tСкачать на Mac\tПолучен")))
                throw new Exception("Постоянные журналы операций");
            Console.WriteLine("PASS: журналы проверки, сравнения, передачи и ошибки");
            Console.WriteLine("PASS: оба направления в одном плане");
            Console.WriteLine("PASS: выбор файлов под фильтром и вложенные каталоги");
            w.Close();
            Console.WriteLine("PASS: история после повторного открытия окна");
            T T<T>(string name) where T : Control => w.FindControl<T>(name)!;
            void Click(string name) => T<Button>(name).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            void Wait()
            {
                var timeout = DateTime.UtcNow.AddSeconds(20);
                while (!T<Button>("Compare").IsEnabled && DateTime.UtcNow < timeout)
                {
                    Dispatcher.UIThread.RunJobs();
                    Thread.Sleep(5);
                }
                if (!T<Button>("Compare").IsEnabled)
                    throw new TimeoutException();
            }
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }
    static string Physical(string path) => path.StartsWith("/var/") ? "/private" + path : path;
}
