using System.Net;
using System.Net.Sockets;
using System.Text;

namespace ProtocolTester.Services;

/// <summary>
/// 单个 UDP 端点：绑定本地端口接收数据，同时向目标地址发送。
/// </summary>
public sealed class UdpSocketService : IDisposable
{
    private UdpClient? _client;
    private CancellationTokenSource? _cts;

    /// <summary>收到数据（工作线程触发，需自行 marshal 到 UI 线程）。</summary>
    public event Action<IPEndPoint, byte[]>? Received;

    public bool IsRunning => _client != null;

    public void Start(int localPort)
    {
        Stop();
        _client = new UdpClient(localPort);
        _cts = new CancellationTokenSource();
        _ = ReceiveLoopAsync(_client, _cts.Token);
    }

    public void Stop()
    {
        _cts?.Cancel();
        _client?.Close();
        _client?.Dispose();
        _client = null;
    }

    public void Send(string ip, int port, string text)
    {
        if (_client == null)
            throw new InvalidOperationException("监听未启动，请先点击「启动监听」");
        var bytes = Encoding.UTF8.GetBytes(text);
        _client.Send(bytes, bytes.Length, ip, port);
    }

    private async Task ReceiveLoopAsync(UdpClient client, CancellationToken ct)
    {
        while (!ct.IsCancellationRequested)
        {
            try
            {
                var result = await client.ReceiveAsync(ct);
                Received?.Invoke(result.RemoteEndPoint, result.Buffer);
            }
            catch (OperationCanceledException)
            {
                break;
            }
            catch (ObjectDisposedException)
            {
                break;
            }
            catch (SocketException)
            {
                // 网络错误（如对端 ICMP 端口不可达），忽略继续收
            }
        }
    }

    public void Dispose() => Stop();
}
