using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Threading;
using ProtocolTester.Services;

namespace ProtocolTester;

/// <summary>MainWindow 的部分类实现（由 XAML 的 partial MainWindow 合并）。</summary>
public partial class MainWindow : Window
{
    private readonly UdpSocketService _motion = new();
    private readonly UdpSocketService _player = new();
    private readonly List<Slider> _axis = new();
    private readonly DispatcherTimer _statusTimer = new(); // device_status 100ms
    private readonly DispatcherTimer _heartbeatTimer = new(); // 心跳
    private readonly DispatcherTimer _scanTimer = new(); // 扫描测试
    private readonly DispatcherTimer _cmdSeqTimer = new(); // 命令序列
    private double _theta,
        _amp = 1,
        _dTheta = Math.PI / 10.0;
    private int _scanLoopsLeft;
    private int _cmdSeqIndex,
        _cmdSeqLoopsLeft;
    private List<string> _cmdSeq = new();
    private int _motionRecvCount,
        _playerRecvCount;
    private readonly List<CheckBox> _effectToggles = new();
    private readonly List<Border> _lights1 = new(); // 设备状态指示灯
    private readonly List<Border> _lights2 = new(); // 平台位置指示灯

    public MainWindow()
    {
        InitializeComponent();
        BuildAxisControls();
        BuildCommandButtons();
        BuildStatusLights();
        txtLog.Document.PagePadding = new Thickness(6, 4, 6, 4);
        BuildEffectToggles(ParseInt(txtEffectCount.Text, 10));
        UpdateEffectPreview();

        _statusTimer.Interval = TimeSpan.FromMilliseconds(100);
        _statusTimer.Tick += (_, _) => SendDeviceStatus();
        _heartbeatTimer.Tick += (_, _) => SendHeartbeat();
        _scanTimer.Tick += (_, _) => ScanTick();
        _cmdSeqTimer.Tick += (_, _) => CmdSeqTick();

        _motion.Received += (ep, bytes) => Dispatcher.Invoke(() => OnMotionReceived(ep, bytes));
        _player.Received += (ep, bytes) => Dispatcher.Invoke(() => OnPlayerReceived(ep, bytes));

        Loaded += (_, _) =>
        {
            TryStartListen(
                _motion,
                txtMotionLocalPort,
                tblMotionState,
                txtMotionTargetIp,
                txtMotionTargetPort
            );
            TryStartListen(
                _player,
                txtPlayerLocalPort,
                tblPlayerState,
                txtPlayerTargetIp,
                txtPlayerTargetPort
            );
        };
        Closed += (_, _) =>
        {
            _statusTimer.Stop();
            _heartbeatTimer.Stop();
            _scanTimer.Stop();
            _cmdSeqTimer.Stop();
            _motion.Dispose();
            _player.Dispose();
        };
    }

    // ---------- 初始化控件 ----------

    private void BuildAxisControls()
    {
        string[] labels = { "俯仰 pitch", "横滚 roll", "偏航 yaw", "纵移 surge", "升沉 heave", "横移 sway" };
        foreach (var label in labels)
        {
            var row = new DockPanel { Margin = new Thickness(6, 2, 6, 2) };
            var name = new TextBlock
            {
                Text = label,
                Width = 110,
                VerticalAlignment = VerticalAlignment.Center
            };
            var value = new TextBlock
            {
                Width = 56,
                TextAlignment = TextAlignment.Right,
                VerticalAlignment = VerticalAlignment.Center,
                Text = "0"
            };
            var slider = new Slider
            {
                Minimum = -1,
                Maximum = 1,
                Value = 0,
                SmallChange = 0.01,
                LargeChange = 0.1,
                IsMoveToPointEnabled = true,
                VerticalAlignment = VerticalAlignment.Center
            };
            slider.ValueChanged += (_, _) => value.Text = slider.Value.ToString("0.###");

            DockPanel.SetDock(name, Dock.Left);
            DockPanel.SetDock(value, Dock.Right);
            row.Children.Add(name);
            row.Children.Add(value);
            row.Children.Add(slider);
            pnlMotionSliders.Items.Add(row);
            _axis.Add(slider);
        }
        txtMotionTargetIp.Focus();
    }

    private void BuildCommandButtons()
    {
        foreach (var (label, cmd) in PlayerProtocol.Commands)
        {
            var b = new Button
            {
                Content = label,
                Padding = new Thickness(8),
                Margin = new Thickness(4, 2, 4, 2)
            };
            b.Click += (_, _) => SendTo(_player, cmd, "播放器中控");
            pnlCmdButtons.Children.Add(b);
        }
    }

    // ---------- 网络 ----------

    private void TryStartListen(
        UdpSocketService svc,
        TextBox portBox,
        TextBlock state,
        TextBox ipBox,
        TextBox portTargetBox
    )
    {
        try
        {
            svc.Start(ParsePort(portBox));
            state.Text = $"监听中 {portBox.Text}";
            state.Foreground = System.Windows.Media.Brushes.Green;
            AppendLog($"[系统] 已在本机 {portBox.Text} 端口启动监听，目标 {ipBox.Text}:{portTargetBox.Text}");
        }
        catch (Exception ex)
        {
            state.Text = "启动失败";
            state.Foreground = System.Windows.Media.Brushes.Red;
            AppendLog("[错误] 监听失败: " + ex.Message);
        }
    }

    private void btnMotionStart_Click(object sender, RoutedEventArgs e) =>
        TryStartListen(
            _motion,
            txtMotionLocalPort,
            tblMotionState,
            txtMotionTargetIp,
            txtMotionTargetPort
        );

    private void btnMotionStop_Click(object sender, RoutedEventArgs e)
    {
        _motion.Stop();
        tblMotionState.Text = "未监听";
        tblMotionState.Foreground = System.Windows.Media.Brushes.Red;
    }

    private void btnPlayerStart_Click(object sender, RoutedEventArgs e) =>
        TryStartListen(
            _player,
            txtPlayerLocalPort,
            tblPlayerState,
            txtPlayerTargetIp,
            txtPlayerTargetPort
        );

    private void btnPlayerStop_Click(object sender, RoutedEventArgs e)
    {
        _player.Stop();
        tblPlayerState.Text = "未监听";
        tblPlayerState.Foreground = System.Windows.Media.Brushes.Red;
    }

    private void SendTo(UdpSocketService svc, string payload, string tag)
    {
        try
        {
            bool isMotion = ReferenceEquals(svc, _motion);
            string ip = (isMotion ? txtMotionTargetIp.Text : txtPlayerTargetIp.Text).Trim();
            int port = ParsePort(isMotion ? txtMotionTargetPort : txtPlayerTargetPort);
            svc.Send(ip, port, payload);
            AppendLog($"[发] {tag} -> {ip}:{port}\r\n{payload}");
        }
        catch (Exception ex)
        {
            AppendLog("[错误] " + ex.Message);
        }
    }

    // ---------- 姿态控制 ----------

    private void btnMotionSend_Click(object sender, RoutedEventArgs e) =>
        SendCurrentMotion("姿态控制(motion)");

    private void SendCurrentMotion(string tag)
    {
        int exec = ParseInt(txtMotionExec.Text, 20);
        string json = MotionProtocol.MotionControl(
            _axis[0].Value,
            _axis[1].Value,
            _axis[2].Value,
            _axis[3].Value,
            _axis[4].Value,
            _axis[5].Value,
            exec
        );
        SendTo(_motion, json, tag);
    }

    private void SetAllAxes(double v)
    {
        foreach (var s in _axis)
            s.Value = v;
    }

    private void btnSixPlus_Click(object sender, RoutedEventArgs e)
    {
        SetAllAxes(1);
        SendCurrentMotion("一键六轴(+1)");
    }

    private void btnSixMinus_Click(object sender, RoutedEventArgs e)
    {
        SetAllAxes(-1);
        SendCurrentMotion("一键六轴(-1)");
    }

    private void btnSixZero_Click(object sender, RoutedEventArgs e)
    {
        SetAllAxes(0);
        SendCurrentMotion("一键六轴(0)");
    }

    private void btnScanStart_Click(object sender, RoutedEventArgs e)
    {
        if (!_motion.IsRunning)
        {
            AppendLog("[错误] 请先启动监听");
            return;
        }
        _amp = Math.Clamp(ParseDouble(txtScanAmp.Text, 1), 0.05, 1);
        _dTheta = Math.PI / 10.0;
        _theta = 0;
        _scanLoopsLeft = ParseInt(txtScanLoops.Text, 0);
        _scanTimer.Interval = TimeSpan.FromMilliseconds(
            Math.Max(20, ParseInt(txtScanStep.Text, 100))
        );
        _scanTimer.Start();
        btnScanStart.IsEnabled = false;
        btnScanStop.IsEnabled = true;
        AppendLog(
            $"[系统] 开始扫描 轴[{cmbScanAxis.Text}] 幅度{_amp} 周期数{(_scanLoopsLeft <= 0 ? "不限" : _scanLoopsLeft.ToString())}"
        );
    }

    private void btnScanStop_Click(object sender, RoutedEventArgs e) => StopScan();

    private void StopScan()
    {
        _scanTimer.Stop();
        btnScanStart.IsEnabled = true;
        btnScanStop.IsEnabled = false;
        AppendLog("[系统] 扫描已停止");
    }

    private void ScanTick()
    {
        _theta += _dTheta;
        double v = _amp * Math.Sin(_theta);
        foreach (var sl in ScanTargets())
            sl.Value = v;
        SendCurrentMotion("扫描");
        if (_scanLoopsLeft > 0 && _theta >= _scanLoopsLeft * 2 * Math.PI)
        {
            foreach (var sl in ScanTargets())
                sl.Value = 0;
            StopScan();
            AppendLog("[系统] 扫描完成");
        }
    }

    private IEnumerable<Slider> ScanTargets()
    {
        int idx = cmbScanAxis.SelectedIndex;
        return idx <= 0 ? _axis : (IEnumerable<Slider>)new[] { _axis[idx - 1] };
    }

    private void btnEffectRebuild_Click(object sender, RoutedEventArgs e)
    {
        int n = Math.Clamp(ParseInt(txtEffectCount.Text, 10), 1, 64);
        BuildEffectToggles(n);
        UpdateEffectPreview();
    }

    private void chkAllEffects_Click(object sender, RoutedEventArgs e)
    {
        foreach (var cb in _effectToggles)
            cb.IsChecked = true;
        SendCurrentEffect();
    }

    private void chkNoneEffects_Click(object sender, RoutedEventArgs e)
    {
        foreach (var cb in _effectToggles)
            cb.IsChecked = false;
        SendCurrentEffect();
    }

    private void BuildEffectToggles(int count)
    {
        spEffectToggles.Items.Clear();
        _effectToggles.Clear();
        for (int i = 1; i <= count; i++)
        {
            var cb = new CheckBox
            {
                Content = $"特效{i}",
                Margin = new Thickness(0, 4, 12, 4),
                IsChecked = false,
                VerticalAlignment = VerticalAlignment.Center
            };
            // 点击即发：勾选变化立即更新预览并发送
            cb.Checked += (_, _) =>
            {
                UpdateEffectPreview();
                SendCurrentEffect();
            };
            cb.Unchecked += (_, _) =>
            {
                UpdateEffectPreview();
                SendCurrentEffect();
            };
            _effectToggles.Add(cb);
            spEffectToggles.Items.Add(cb);
        }
    }

    private void SendCurrentEffect()
    {
        if (!_motion.IsRunning || _effectToggles.Count == 0)
            return;
        var list = _effectToggles.Select(cb => cb.IsChecked == true ? 1 : 0).ToArray();
        SendTo(
            _motion,
            MotionProtocol.EffectControl(list),
            $"姿态控制(effect:{string.Join(",", list)})"
        );
    }

    private void UpdateEffectPreview()
    {
        if (_effectToggles.Count == 0)
            return;
        var s = string.Join(",", _effectToggles.Select(cb => cb.IsChecked == true ? "1" : "0"));
        lblEffectPreview.Text = $"当前：{s}";
    }

    private void btnGameStart_Click(object sender, RoutedEventArgs e) =>
        SendTo(_motion, MotionProtocol.GameControl("start"), "姿态控制(game:start)");

    private void btnGameStop_Click(object sender, RoutedEventArgs e) =>
        SendTo(_motion, MotionProtocol.GameControl("stop"), "姿态控制(game:stop)");

    private void btnProjOpen_Click(object sender, RoutedEventArgs e) =>
        SendTo(_motion, MotionProtocol.ProjectorControl("open"), "姿态控制(投影 open)");

    private void btnProjClose_Click(object sender, RoutedEventArgs e) =>
        SendTo(_motion, MotionProtocol.ProjectorControl("close"), "姿态控制(投影 close)");

    private void btnProjLaserOpen_Click(object sender, RoutedEventArgs e) =>
        SendTo(_motion, MotionProtocol.ProjectorControl("laser_open"), "姿态控制(激光 open)");

    private void btnProjLaserClose_Click(object sender, RoutedEventArgs e) =>
        SendTo(_motion, MotionProtocol.ProjectorControl("laser_close"), "姿态控制(激光 close)");

    private void btnMotionRawSend_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrWhiteSpace(txtMotionRaw.Text))
            return;
        SendTo(_motion, txtMotionRaw.Text, "姿态控制(原始)");
    }

    private void chkSimulateStatus_Toggled(object sender, RoutedEventArgs e)
    {
        if (chkSimulateStatus.IsChecked == true)
            _statusTimer.Start();
        else
            _statusTimer.Stop();
    }

    private void SendDeviceStatus()
    {
        if (!_motion.IsRunning)
            return;
        try
        {
            _motion.Send(
                txtMotionTargetIp.Text.Trim(),
                ParsePort(txtMotionTargetPort),
                MotionProtocol.DeviceStatus(txtStatus1.Text, txtStatus2.Text)
            );
        }
        catch
        { /* 周期性发送失败静默 */
        }
    }

    private void OnMotionReceived(System.Net.IPEndPoint ep, byte[] bytes)
    {
        string text = Encoding.UTF8.GetString(bytes);
        _motionRecvCount++;
        tblMotionRecv.Text = _motionRecvCount.ToString();

        // 更新仪表盘：解析 device_status 具体字段
        var ds = MotionProtocol.ParseDeviceStatus(text);
        if (ds is { } s)
            UpdateDeviceDashboard(s);
        else
            // 非状态报文：更新实时反馈文本
            lblMotionFeed.Text =
                $"[{DateTime.Now:HH:mm:ss.fff}] {ep}\n{MotionProtocol.DescribeFeedback(text)}";

        if (chkAutoReply.IsChecked == true)
        {
            var parsed = MotionProtocol.ParseIncoming(text);
            if (parsed is { } p)
            {
                string? reply = p.Type switch
                {
                    "game_control" => MotionProtocol.ReplyGameControl(p.Command ?? ""),
                    "projector_control" => MotionProtocol.ReplyProjectorControl(p.Command ?? ""),
                    _ => null
                };
                if (reply != null)
                {
                    try
                    {
                        _motion.Send(ep.Address.ToString(), ep.Port, reply);
                        AppendLog($"[发] 自动reply -> {ep}");
                    }
                    catch { }
                }
            }
        }

        bool isStatus = text.Contains("\"device_status\"");
        if (isStatus && chkFilterPeriodic.IsChecked == true)
            return;
        AppendLog($"[收] {ep} {MotionProtocol.DescribeDeviceStatus(text)}");
    }

    /// <summary>用最新 device_status 刷新仪表盘卡片（设备状态 + 平台位置）。</summary>
    private void UpdateDeviceDashboard(
        (int Code1, int Code2, string Name1, string Name2, string Tone1, string Tone2) s
    )
    {
        var c1 = ColorConverter.ConvertFromString(s.Tone1) as Color?;
        var c2 = ColorConverter.ConvertFromString(s.Tone2) as Color?;
        var b1 = new SolidColorBrush(c1 ?? Colors.Gray);
        var b2 = new SolidColorBrush(c2 ?? Colors.Gray);

        lblDeviceName.Text = s.Name1;
        lblDeviceRaw.Text = $"原始值: {s.Code1}";
        lblPosName.Text = s.Name2;
        lblPosRaw.Text = $"原始值: {s.Code2}";
        dotDevice.Fill = b1;
        dotPos.Fill = b2;
        cardDevice.BorderBrush = b1;
        cardPos.BorderBrush = b2;
        lblDevTime.Text = DateTime.Now.ToString("HH:mm:ss.fff");

        // 指示灯矩阵：命中项高亮，其余置灰
        for (int i = 0; i < _lights1.Count; i++)
            SetStatusLight(_lights1[i], i == s.Code1, s.Tone1);
        for (int i = 0; i < _lights2.Count; i++)
            SetStatusLight(_lights2[i], i == s.Code2, s.Tone2);
    }

    /// <summary>构建设备状态/平台位置指示灯矩阵。</summary>
    private void BuildStatusLights()
    {
        _lights1.Clear();
        foreach (var name in MotionProtocol.Status1Names)
            _lights1.Add(MakeStatusLight(name));
        pnlStatus1.Items.Clear();
        foreach (var b in _lights1)
            pnlStatus1.Items.Add(b);

        _lights2.Clear();
        foreach (var name in MotionProtocol.Status2Names)
            _lights2.Add(MakeStatusLight(name));
        pnlStatus2.Items.Clear();
        foreach (var b in _lights2)
            pnlStatus2.Items.Add(b);
    }

    private static Border MakeStatusLight(string name) =>
        new()
        {
            CornerRadius = new CornerRadius(12),
            Background = new SolidColorBrush(Color.FromRgb(0xF1, 0xF5, 0xF9)),
            BorderBrush = new SolidColorBrush(Color.FromRgb(0xE2, 0xE8, 0xF0)),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(10, 4, 10, 4),
            Margin = new Thickness(0, 2, 6, 2),
            Child = new TextBlock
            {
                Text = name,
                FontSize = 12,
                Foreground = new SolidColorBrush(Color.FromRgb(0x66, 0x70, 0x85))
            }
        };

    private static void SetStatusLight(Border light, bool active, string tone)
    {
        var tb = (TextBlock)light.Child;
        if (active)
        {
            var c = ColorConverter.ConvertFromString(tone) as Color? ?? Colors.Gray;
            light.Background = new SolidColorBrush(SoftTone(tone));
            light.BorderBrush = new SolidColorBrush(c);
            light.BorderThickness = new Thickness(1.5);
            tb.Foreground = new SolidColorBrush(c);
            tb.FontWeight = FontWeights.Bold;
        }
        else
        {
            light.Background = new SolidColorBrush(Color.FromRgb(0xF1, 0xF5, 0xF9));
            light.BorderBrush = new SolidColorBrush(Color.FromRgb(0xE2, 0xE8, 0xF0));
            light.BorderThickness = new Thickness(1);
            tb.Foreground = new SolidColorBrush(Color.FromRgb(0x66, 0x70, 0x85));
            tb.FontWeight = FontWeights.Normal;
        }
    }

    private static Color SoftTone(string tone) =>
        tone switch
        {
            "#16A34A" => Color.FromRgb(0xEC, 0xFD, 0xF5),
            "#E81123" => Color.FromRgb(0xFE, 0xF2, 0xF2),
            "#F59E0B" => Color.FromRgb(0xFF, 0xFB, 0xEB),
            "#2563EB" => Color.FromRgb(0xEF, 0xF6, 0xFF),
            _ => Color.FromRgb(0xF1, 0xF5, 0xF9)
        };

    // ---------- 播放器中控 ----------

    private void btnPlay_Click(object sender, RoutedEventArgs e)
    {
        int n = ParseInt(txtPlayN.Text, 1);
        SendTo(_player, PlayerProtocol.Play(n), $"播放器中控(p{n})");
    }

    private void btnVolume_Click(object sender, RoutedEventArgs e) =>
        SendTo(
            _player,
            PlayerProtocol.Volume((int)sliderVol.Value),
            $"播放器中控(volume|{(int)sliderVol.Value})"
        );

    private void btnPlayerRawSend_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrWhiteSpace(txtPlayerRaw.Text))
            return;
        SendTo(_player, txtPlayerRaw.Text, "播放器中控(原始)");
    }

    private void chkHeartbeat_Toggled(object sender, RoutedEventArgs e)
    {
        if (chkHeartbeat.IsChecked == true)
            _heartbeatTimer.Start();
        else
            _heartbeatTimer.Stop();
    }

    private void SendHeartbeat()
    {
        if (!_player.IsRunning)
            return;
        _heartbeatTimer.Interval = TimeSpan.FromMilliseconds(
            Math.Max(50, ParseInt(txtHearbtInterval.Text, 1000))
        );
        try
        {
            string hb = PlayerProtocol.Heartbeat(
                txtHearbtIp.Text.Trim(),
                txtHearbtMac.Text.Trim(),
                txtHbCode1.Text,
                txtHbCode2.Text,
                txtHbCode3.Text
            );
            _player.Send(txtPlayerTargetIp.Text.Trim(), ParsePort(txtPlayerTargetPort), hb);
            if (chkFilterPeriodic.IsChecked != true)
                AppendLog(
                    $"[发] 心跳 -> {txtPlayerTargetIp.Text.Trim()}:{txtPlayerTargetPort.Text}\r\n{hb}"
                );
        }
        catch
        { /* 周期性发送失败静默 */
        }
    }

    private void btnCmdSeqStart_Click(object sender, RoutedEventArgs e)
    {
        var cmds = txtCmdSeq.Text.Split(
            new[] { '\r', '\n', ',', ';' },
            StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries
        );
        if (cmds.Length == 0)
            return;
        if (!_player.IsRunning)
        {
            AppendLog("[错误] 请先启动监听");
            return;
        }
        _cmdSeq = cmds.ToList();
        _cmdSeqIndex = 0;
        _cmdSeqLoopsLeft = Math.Max(1, ParseInt(txtCmdLoops.Text, 1));
        _cmdSeqTimer.Interval = TimeSpan.FromMilliseconds(
            Math.Max(50, ParseInt(txtCmdInterval.Text, 500))
        );
        _cmdSeqTimer.Start();
        btnCmdSeqStart.IsEnabled = false;
        btnCmdSeqStop.IsEnabled = true;
        AppendLog($"[系统] 开始下发命令序列，共 {cmds.Length} 条，循环 {_cmdSeqLoopsLeft} 次");
    }

    private void btnCmdSeqStop_Click(object sender, RoutedEventArgs e) => StopCmdSeq();

    private void StopCmdSeq()
    {
        _cmdSeqTimer.Stop();
        btnCmdSeqStart.IsEnabled = true;
        btnCmdSeqStop.IsEnabled = false;
        AppendLog("[系统] 命令序列已停止");
    }

    private void CmdSeqTick()
    {
        if (_cmdSeq.Count == 0)
        {
            StopCmdSeq();
            return;
        }
        string cmd = _cmdSeq[_cmdSeqIndex];
        SendTo(_player, cmd, "播放器中控(序列)");
        _cmdSeqIndex++;
        if (_cmdSeqIndex >= _cmdSeq.Count)
        {
            _cmdSeqIndex = 0;
            _cmdSeqLoopsLeft--;
            if (_cmdSeqLoopsLeft <= 0)
                StopCmdSeq();
        }
    }

    private void OnPlayerReceived(System.Net.IPEndPoint ep, byte[] bytes)
    {
        string text = Encoding.UTF8.GetString(bytes);
        _playerRecvCount++;
        tblPlayerRecv.Text = _playerRecvCount.ToString();
        // 实时反馈面板：解析心跳/时间同步的具体字段
        lblPlayerFeed.Text =
            $"[{DateTime.Now:HH:mm:ss.fff}] {ep}\n{PlayerProtocol.DescribeHeartbeatFeed(text)}";

        bool isHeartbeat = text.TrimStart().StartsWith("#");
        if (isHeartbeat && chkFilterPeriodic.IsChecked == true)
            return;
        AppendLog($"[收] {ep} {PlayerProtocol.Describe(text)}");
    }

    // ---------- 日志 / 工具 ----------

    private void AppendLog(string line)
    {
        var color = line.StartsWith("[发]")
            ? System.Windows.Media.Brushes.RoyalBlue
            : line.StartsWith("[收]")
                ? System.Windows.Media.Brushes.SeaGreen
                : line.StartsWith("[错误]")
                    ? System.Windows.Media.Brushes.Red
                    : line.StartsWith("[系统]")
                        ? System.Windows.Media.Brushes.DimGray
                        : System.Windows.Media.Brushes.Black;
        var p = new Paragraph(new Run($"[{DateTime.Now:HH:mm:ss.fff}] {line}"))
        {
            Margin = new Thickness(0),
            Foreground = color
        };
        txtLog.Document.Blocks.Add(p);
        txtLog.ScrollToEnd();
    }

    private void btnLogClear_Click(object sender, RoutedEventArgs e) =>
        txtLog.Document.Blocks.Clear();

    private void btnEmergency_Click(object sender, RoutedEventArgs e) => EmergencyStop();

    private void Window_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        // Esc：任意焦点下最快触发应急停机
        if (e.Key == System.Windows.Input.Key.Escape)
        {
            EmergencyStop();
            e.Handled = true;
        }
    }

    private void EmergencyStop()
    {
        try
        {
            // 1. 停掉所有自动化
            _scanTimer.Stop();
            _cmdSeqTimer.Stop();
            _statusTimer.Stop();
            _heartbeatTimer.Stop();
            chkSimulateStatus.IsChecked = false;
            chkHeartbeat.IsChecked = false;
            btnScanStart.IsEnabled = true;
            btnScanStop.IsEnabled = false;
            btnCmdSeqStart.IsEnabled = true;
            btnCmdSeqStop.IsEnabled = false;

            // 2. 滑条归零（视觉）并下发归零运动 + 车辆回位
            SetAllAxes(0);
            SendTo(_motion, MotionProtocol.MotionControl(0, 0, 0, 0, 0, 0, 50), "紧急停止(六轴归零)");
            SendTo(_motion, MotionProtocol.GameControl("stop"), "紧急停止(车辆回位)");

            AppendLog("[错误] ⚠ 已触发紧急停止：停止所有自动化并下发“归零+车辆停止”");
        }
        catch { }
    }

    private static int ParsePort(TextBox box)
    {
        if (!int.TryParse(box.Text, out int p) || p < 1 || p > 65535)
            throw new Exception($"无效端口: {box.Text}");
        return p;
    }

    private static int ParseInt(string s, int def) => int.TryParse(s, out int v) ? v : def;

    private static double ParseDouble(string s, double def) =>
        double.TryParse(
            s,
            System.Globalization.NumberStyles.Float,
            System.Globalization.CultureInfo.InvariantCulture,
            out var v
        )
            ? v
            : def;
}
