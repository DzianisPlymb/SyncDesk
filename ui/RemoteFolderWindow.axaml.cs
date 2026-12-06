using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;

namespace SyncDesk;

public partial class RemoteFolderWindow : Window
{
    private string current = "/";
    private bool loaded;
    private bool closed;
    private IntPtr context;
    public required Profile Connection { private get; init; }

    public RemoteFolderWindow()
    {
        InitializeComponent();
        Opened += OnOpened;
        Closed += (_, _) =>
        {
            closed = true;
            if (context != IntPtr.Zero)
                Native.sd_cancel(context);
        };
        Folders.SelectionChanged += (_, _) => UpdateButtons();
    }

    private async void OnOpened(object? sender, EventArgs e)
    {
        string path = Connection.Remote;
        await Navigate(Path.IsPathFullyQualified(path)
            ? Path.TrimEndingDirectorySeparator(Path.GetFullPath(path)) : "/");
    }

    private string? SelectedPath => Folders.SelectedItem is string name ? Path.Combine(current, name) : null;

    private void UpdateButtons()
    {
        bool idle = context == IntPtr.Zero;
        Up.IsEnabled = idle && current != "/";
        Enter.IsEnabled = idle && SelectedPath != null;
        Choose.IsEnabled = idle && loaded && (SelectedPath != null || current != "/");
    }

    private async Task Navigate(string path)
    {
        if (context != IntPtr.Zero || closed)
            return;
        current = path;
        loaded = false;
        Location.Text = path;
        Folders.ItemsSource = null;
        Message.Text = "Чтение папок…";
        try
        {
            context = Native.sd_new("", path, Connection.Host, Connection.User, Connection.Port, "");
            if (context == IntPtr.Zero)
                throw new InvalidOperationException("Не удалось открыть соединение");
            UpdateButtons();
            var names = await Task.Run(() =>
            {
                int count = Native.sd_list_folders(context);
                if (count < 0)
                    throw new IOException(Native.Text(Native.sd_message(context)));
                return Enumerable.Range(0, count).Select(i => Native.Text(Native.sd_folder(context, i))).ToArray();
            });
            if (!closed)
            {
                Folders.ItemsSource = names;
                loaded = true;
                Message.Text = names.Length == 0 ? "Вложенных папок нет" : "";
            }
        }
        catch (Exception ex)
        {
            Message.Text = ex.Message;
        }
        finally
        {
            if (context != IntPtr.Zero)
                Native.sd_free(context);
            context = IntPtr.Zero;
            UpdateButtons();
        }
    }

    private async void GoUp(object? sender, RoutedEventArgs e) =>
        await Navigate(Path.GetDirectoryName(current) ?? "/");

    private async Task OpenSelected()
    {
        if (SelectedPath is string path)
            await Navigate(path);
    }

    private async void OpenFolder(object? sender, RoutedEventArgs e) => await OpenSelected();
    private async void OpenDoubleTapped(object? sender, TappedEventArgs e) => await OpenSelected();
    private void Accept(object? sender, RoutedEventArgs e) => Close(SelectedPath ?? current);
    private void Cancel(object? sender, RoutedEventArgs e) => Close();
}
