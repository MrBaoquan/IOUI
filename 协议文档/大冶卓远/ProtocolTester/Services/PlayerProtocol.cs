using System.Text;

namespace ProtocolTester.Services;

/// <summary>通用播放器中控协议：命令常量与心跳报文。</summary>
public static class PlayerProtocol
{
    public static readonly (string Label, string Command)[] Commands =
    {
        ("停止 stop", "stop"),
        ("前进 carforward", "carforward"),
        ("后退 cartozero", "cartozero"),
        ("开门 opencurtain", "opencurtain"),
        ("关门 closecurtain", "closecurtain"),
        ("关灯 openservo", "openservo"),
        ("开灯 closeservo", "closeservo"),
        ("重启电脑 resetpc", "resetpc"),
        ("关电脑 closepc", "closepc"),
        ("开投影 openprojector", "openprojector"),
        ("关投影 closeprojector", "closeprojector"),
        ("获取列表 getmovies", "getmovies"),
    };

    /// <summary>心跳： #ip#mac#code1#code2#code3####</summary>
    public static string Heartbeat(
        string ip,
        string mac,
        string code1 = "0",
        string code2 = "0",
        string code3 = "0"
    )
    {
        return $"#{ip}#{mac}#{code1}#{code2}#{code3}####";
    }

    public static string Play(int n) => $"p{n}";

    public static string Volume(int percent) => $"volume|{percent}";

    /// <summary>把收到的文本渲染成可读日志。</summary>
    public static string Describe(string text)
    {
        var t = text.Trim();
        if (t.StartsWith("#"))
            return "心跳包 " + t;
        if (t.StartsWith(":"))
            return "时间同步 " + t;
        return t;
    }

    /// <summary>解析心跳并展开为多行： #ip#mac#code1#code2#code3####</summary>
    public static string DescribeHeartbeatFeed(string text)
    {
        var t = text.Trim();
        if (t.StartsWith("#"))
        {
            var parts = t.Trim('#').Split('#');
            string ip = parts.Length > 0 ? parts[0] : "";
            string mac = parts.Length > 1 ? parts[1] : "";
            string c1 = parts.Length > 2 ? parts[2] : "";
            string c2 = parts.Length > 3 ? parts[3] : "";
            string c3 = parts.Length > 4 ? parts[4] : "";
            return $"播放器IP：{ip}\nMAC：{mac}\n状态码：{c1}/{c2}/{c3}";
        }
        if (t.StartsWith(":"))
            return $"时间同步：{t}";
        return t;
    }
}
