using System.Runtime.InteropServices;

namespace SyncDesk;

internal static class Native
{
    private const string Lib = "syncdesk";

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void Progress(int row, IntPtr path, IntPtr status, ulong done, ulong total);

    internal static string Text(IntPtr p) => Marshal.PtrToStringUTF8(p) ?? "";

    [DllImport(Lib)]
    internal static extern IntPtr sd_new(string local, string remote, string host, string user, string port, string masks);

    [DllImport(Lib)]
    internal static extern void sd_free(IntPtr ctx);

    [DllImport(Lib)]
    internal static extern void sd_cancel(IntPtr ctx);

    [DllImport(Lib)]
    internal static extern int sd_list_folders(IntPtr ctx);

    [DllImport(Lib)]
    internal static extern IntPtr sd_folder(IntPtr ctx, int row);

    [DllImport(Lib)]
    internal static extern int sd_probe(IntPtr ctx);

    [DllImport(Lib)]
    internal static extern int sd_compare_directions(IntPtr ctx, int directions);

    [DllImport(Lib)]
    internal static extern int sd_set_selected(IntPtr ctx, int row, int selected);

    [DllImport(Lib)]
    internal static extern int sd_execute(IntPtr ctx, Progress progress);

    [DllImport(Lib)]
    internal static extern int sd_count(IntPtr ctx);

    [DllImport(Lib)]
    internal static extern IntPtr sd_path(IntPtr ctx, int row);

    [DllImport(Lib)]
    internal static extern IntPtr sd_action(IntPtr ctx, int row);

    [DllImport(Lib)]
    internal static extern IntPtr sd_result(IntPtr ctx, int row);

    [DllImport(Lib)]
    internal static extern IntPtr sd_message(IntPtr ctx);
}
