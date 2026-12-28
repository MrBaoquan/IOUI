using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

internal static unsafe class Program
{
    private static string PluginPath = Environment.GetEnvironmentVariable("IOUI_NETIO_PLUGIN") ?? Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "../../../../../../Binaries/Win64/Release/IOUI-Win64-NETIO.dll"));
    private static IntPtr _library;

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate IntPtr InitializeDelegate();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int SetPluginRuntimeRootDelegate([MarshalAs(UnmanagedType.LPStr)] string root);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int OpenDeviceDelegate(byte index);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int CloseDeviceDelegate(byte index);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int WritePluginChannelDelegate(byte index, [MarshalAs(UnmanagedType.LPStr)] string channel, byte[] data, uint size);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int SetDispatcherDelegate(byte index, PluginDispatcher dispatcher, IntPtr userData);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void PluginDispatcher(byte index, [MarshalAs(UnmanagedType.LPStr)] string channel, IntPtr data, uint size, IntPtr userData);

    private static T Export<T>(string name) where T : Delegate => Marshal.GetDelegateForFunctionPointer<T>(NativeLibrary.GetExport(_library, name));

    private static void Main(string[] args)
    {
        var role = args.Length > 0 ? args[0] : "receiver";
        var root = Path.GetFullPath(args.Length > 1 ? args[1] : Path.Combine(AppContext.BaseDirectory, "runtime"));
        var port = args.Length > 2 ? args[2] : "19601";
        var target = args.Length > 3 ? args[3] : "127.0.0.1:19600";
        Directory.CreateDirectory(Path.Combine(root, "Config", "NETIO"));
        Directory.CreateDirectory(Path.Combine(root, "Logs"));
        var remotes = role == "sender" ? $"\nremotes={target}" : "";
File.WriteAllText(Path.Combine(root, "Config", "NETIO", "config.ini"), $"[default]\nprotocol=ws\nport={port}\nws_path=/ws\nself_name={role}\n{remotes}\n\n[device_0]\nprotocol=ws\nport={port}\nws_path=/ws\n{remotes}\n");
        _library = NativeLibrary.Load(PluginPath);
        var setRoot = Export<SetPluginRuntimeRootDelegate>("SetPluginRuntimeRoot");
        var initialize = Export<InitializeDelegate>("Initialize");
        var open = Export<OpenDeviceDelegate>("OpenDevice");
        var close = Export<CloseDeviceDelegate>("CloseDevice");
        var write = Export<WritePluginChannelDelegate>("WritePluginChannel");
        var dispatcher = Export<SetDispatcherDelegate>("SetPluginChannelDispatcher");
        Console.WriteLine($"ROOT {setRoot(root)} INIT {(initialize() != IntPtr.Zero)} OPEN {open(0)}");
        var received = new StringBuilder();
        PluginDispatcher callback = (index, channel, data, size, userData) =>
        {
            var bytes = new byte[size];
            if (data != IntPtr.Zero && size > 0) Marshal.Copy(data, bytes, 0, (int)size);
            var text = Encoding.UTF8.GetString(bytes);
            received.Append(text);
            File.AppendAllText(Path.Combine(root, "received.log"), channel + ":" + text + Environment.NewLine);
            Console.WriteLine("RECEIVED " + channel + " " + text);
        };
        Console.WriteLine("DISPATCH " + dispatcher(0, callback, IntPtr.Zero));
        Thread.Sleep(role == "sender" ? 4000 : 2000);
        if (role == "sender")
        {
            var payload = "{\"target\":\"" + target + "\",\"payload\":\"hub-smoke\",\"ttlMs\":5000,\"idempotencyKey\":\"hub-smoke-1\"}";
            var bytes = Encoding.UTF8.GetBytes(payload);
            Console.WriteLine("SEND " + write(0, "_hub", bytes, (uint)bytes.Length));
        }
        Thread.Sleep(role == "receiver" ? 25000 : 7000);
        Console.WriteLine("DONE " + role + " received=" + received);
        close(0);
        GC.KeepAlive(callback);
    }
}