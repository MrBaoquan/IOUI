using System.Text.Json;

namespace ProtocolTester.Services;

/// <summary>通用姿态控制协议：报文生成与解析。</summary>
public static class MotionProtocol
{
    // 轨道影院设备状态 枚举翻译（status_code_1）
    public static readonly string[] Status1Names =
    {
        "无错误",
        "电缸错误",
        "电动缸开始复位",
        "电动缸复位完成",
        "车辆返回后电动缸自动复位",
        "车辆返回",
        "设备已停止",
        "电机前进已执行",
        "电机后退已执行",
        "电机停止",
        "门已打开",
        "门已关闭",
        "车辆没有前进"
    };

    // 轨道影院平台位置 枚举翻译（status_code_2）
    public static readonly string[] Status2Names = { "车辆位置未知", "已到前站点", "已到后站点" };

    public static string MotionControl(
        double pitch,
        double roll,
        double yaw,
        double surge,
        double heave,
        double sway,
        int executeMs
    )
    {
        return JsonSerializer.Serialize(
            new
            {
                type = "motion_control",
                data = new
                {
                    pitch = Fmt(pitch),
                    roll = Fmt(roll),
                    yaw = Fmt(yaw),
                    surge = Fmt(surge),
                    heave = Fmt(heave),
                    sway = Fmt(sway),
                    execute_time = executeMs.ToString()
                }
            }
        );
    }

    public static string EffectControl(IReadOnlyList<int> effects)
    {
        return JsonSerializer.Serialize(new { type = "effect_control", data = new { effects } });
    }

    public static string GameControl(string command)
    {
        return JsonSerializer.Serialize(new { type = "game_control", data = new { command } });
    }

    public static string ProjectorControl(string command)
    {
        return JsonSerializer.Serialize(new { type = "projector_control", data = new { command } });
    }

    public static string DeviceStatus(string code1, string code2)
    {
        return JsonSerializer.Serialize(
            new
            {
                type = "device_status",
                data = new { status_code_1 = code1, status_code_2 = code2 }
            }
        );
    }

    public static string ReplyGameControl(
        string command,
        string errorCode = "0",
        string errorStr = ""
    )
    {
        return JsonSerializer.Serialize(
            new
            {
                type = "reply_game_control",
                data = new { command },
                error_code = errorCode,
                error_str = errorStr
            }
        );
    }

    public static string ReplyProjectorControl(string command)
    {
        return JsonSerializer.Serialize(
            new { type = "reply_projector_control", data = new { command } }
        );
    }

    /// <summary>解析收到的 JSON，返回 (type, command)。解析失败返回 null。</summary>
    public static (string Type, string? Command)? ParseIncoming(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            if (!root.TryGetProperty("type", out var typeEl))
                return null;

            string type = typeEl.GetString() ?? "";
            string? command = null;
            if (
                root.TryGetProperty("data", out var data)
                && data.TryGetProperty("command", out var cmd)
            )
                command = cmd.GetString();

            return (type, command);
        }
        catch (JsonException)
        {
            return null;
        }
    }

    /// <summary>
    /// 解析 device_status 为结构化数据，用于仪表盘着色。
    /// Tone: 正常=绿 / 进行中=黄 / 故障=红 / 未知=灰
    /// </summary>
    public static (
        int Code1,
        int Code2,
        string Name1,
        string Name2,
        string Tone1,
        string Tone2
    )? ParseDeviceStatus(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            if (root.GetProperty("type").GetString() != "device_status")
                return null;
            var data = root.GetProperty("data");
            var c1 = ReadValue(data.GetProperty("status_code_1"));
            var c2 = ReadValue(data.GetProperty("status_code_2"));
            int i1 = int.TryParse(c1, out var v1) ? v1 : -1;
            int i2 = int.TryParse(c2, out var v2) ? v2 : -1;

            string n1 = i1 >= 0 && i1 < Status1Names.Length ? Status1Names[i1] : c1 ?? "?";
            string n2 = i2 >= 0 && i2 < Status2Names.Length ? Status2Names[i2] : c2 ?? "?";

            // 设备状态着色：电缸错误/车辆没有前进 = 故障；复位/执行/返回等 = 进行中；0 = 正常
            string tone1 = i1 switch
            {
                0 => "#16A34A",
                1 or 12 => "#E81123",
                >= 2 => "#F59E0B",
                _ => "#94A3B8"
            };
            // 平台位置着色：前站=蓝 后站=绿 未知=灰
            string tone2 = i2 switch
            {
                1 => "#2563EB",
                2 => "#16A34A",
                _ => "#94A3B8"
            };

            return (i1, i2, n1, n2, tone1, tone2);
        }
        catch
        {
            return null;
        }
    }

    /// <summary>把 device_status 报文转成可读文本。</summary>
    public static string DescribeDeviceStatus(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            var data = doc.RootElement.GetProperty("data");
            var c1 = ReadValue(data.GetProperty("status_code_1"));
            var c2 = ReadValue(data.GetProperty("status_code_2"));
            var n1 =
                int.TryParse(c1, out var i1) && i1 >= 0 && i1 < Status1Names.Length
                    ? Status1Names[i1]
                    : c1;
            var n2 =
                int.TryParse(c2, out var i2) && i2 >= 0 && i2 < Status2Names.Length
                    ? Status2Names[i2]
                    : c2;
            return $"device_status 设备状态[{n1}] 平台位置[{n2}]";
        }
        catch (Exception)
        {
            return json;
        }
    }

    /// <summary>把收到的 JSON 解析成可读的多行反馈（用于实时面板）。</summary>
    public static string DescribeFeedback(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            string type = root.GetProperty("type").GetString() ?? "";
            switch (type)
            {
                case "device_status":
                    return DescribeDeviceStatus(json);
                case "reply_game_control":
                {
                    var d = root.GetProperty("data");
                    string cmd = ReadValue(d.GetProperty("command"));
                    string code = root.TryGetProperty("error_code", out var ec)
                        ? ReadValue(ec)
                        : "0";
                    string err = root.TryGetProperty("error_str", out var es) ? ReadValue(es) : "";
                    return $"游戏控制返回：command={cmd}｜error_code={code}｜error_str={err}";
                }
                case "reply_projector_control":
                {
                    var d = root.GetProperty("data");
                    string cmd = ReadValue(d.GetProperty("command"));
                    return $"投影控制返回：command={cmd}";
                }
                default:
                    return json;
            }
        }
        catch
        {
            return json;
        }
    }

    private static string Fmt(double v) =>
        v.ToString("0.###", System.Globalization.CultureInfo.InvariantCulture);

    /// <summary>兼容 JSON 字符串与数字两种取值（真实设备常发数字，文档示例是字符串）。</summary>
    private static string ReadValue(JsonElement el) =>
        el.ValueKind switch
        {
            JsonValueKind.String => el.GetString() ?? "",
            JsonValueKind.Number => el.GetRawText(),
            _ => ""
        };
}
