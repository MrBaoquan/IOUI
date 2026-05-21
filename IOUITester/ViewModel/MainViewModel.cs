using IOToolkit;
using ReactiveUI;
using System;
using System.Collections.Generic;
using System.Reactive;
using System.Reactive.Disposables;
using System.Reactive.Linq;
using System.Text;
using System.Text.Json;

namespace IOUITester.ViewModel
{
    public class MainViewModel : ReactiveObject, IActivatableViewModel
    {
        private readonly Dictionary<string, bool> _effects = new(StringComparer.OrdinalIgnoreCase);
        private IODevice? _simulator;
        private int _eventHandlerId = -1;
        private string _status = "Ready";
        private string _capabilitiesJson = string.Empty;
        private string _snapshotJson = string.Empty;
        private string _ioJson = string.Empty;
        private string _eventLog = string.Empty;
        private string _genericDoChannel = "0";
        private string _genericDoValue = "1";
        private string _genericDiChannel = "0";
        private string _genericDiValue = "1";
        private string _genericAdChannel = "0";
        private string _genericAdValue = "100";
        private double _doorPositionPercent;
        private double _doorAngle;
        private string _doorStateText = "Door: unknown";
        private string _effectsText = "Effects: unknown";

        public ViewModelActivator Activator { get; }

        public ReactiveCommand<Unit, Unit> LoadCommand { get; }
        public ReactiveCommand<Unit, Unit> QueryCapabilitiesCommand { get; }
        public ReactiveCommand<Unit, Unit> RefreshSnapshotCommand { get; }
        public ReactiveCommand<Unit, Unit> DoorOpenCommand { get; }
        public ReactiveCommand<Unit, Unit> DoorCloseCommand { get; }
        public ReactiveCommand<Unit, Unit> ResetCommand { get; }
        public ReactiveCommand<Unit, Unit> RpcDoorOpenCommand { get; }
        public ReactiveCommand<Unit, Unit> RpcDoorCloseCommand { get; }
        public ReactiveCommand<Unit, Unit> SetGenericDoCommand { get; }
        public ReactiveCommand<Unit, Unit> SetGenericDiCommand { get; }
        public ReactiveCommand<Unit, Unit> SetGenericAdCommand { get; }
        public ReactiveCommand<string, Unit> ToggleEffectCommand { get; }

        public string Status
        {
            get => _status;
            private set => this.RaiseAndSetIfChanged(ref _status, value);
        }

        public string CapabilitiesJson
        {
            get => _capabilitiesJson;
            private set => this.RaiseAndSetIfChanged(ref _capabilitiesJson, value);
        }

        public string SnapshotJson
        {
            get => _snapshotJson;
            private set => this.RaiseAndSetIfChanged(ref _snapshotJson, value);
        }

        public string IoJson
        {
            get => _ioJson;
            private set => this.RaiseAndSetIfChanged(ref _ioJson, value);
        }

        public string GenericDoChannel
        {
            get => _genericDoChannel;
            set => this.RaiseAndSetIfChanged(ref _genericDoChannel, value);
        }

        public string GenericDoValue
        {
            get => _genericDoValue;
            set => this.RaiseAndSetIfChanged(ref _genericDoValue, value);
        }

        public string GenericDiChannel
        {
            get => _genericDiChannel;
            set => this.RaiseAndSetIfChanged(ref _genericDiChannel, value);
        }

        public string GenericDiValue
        {
            get => _genericDiValue;
            set => this.RaiseAndSetIfChanged(ref _genericDiValue, value);
        }

        public string GenericAdChannel
        {
            get => _genericAdChannel;
            set => this.RaiseAndSetIfChanged(ref _genericAdChannel, value);
        }

        public string GenericAdValue
        {
            get => _genericAdValue;
            set => this.RaiseAndSetIfChanged(ref _genericAdValue, value);
        }

        public string EventLog
        {
            get => _eventLog;
            private set => this.RaiseAndSetIfChanged(ref _eventLog, value);
        }

        public double DoorPositionPercent
        {
            get => _doorPositionPercent;
            private set
            {
                this.RaiseAndSetIfChanged(ref _doorPositionPercent, value);
                this.RaisePropertyChanged(nameof(DoorPositionText));
            }
        }

        public string DoorPositionText => $"{DoorPositionPercent:0}% / {_doorAngle:0} deg";

        public string DoorStateText
        {
            get => _doorStateText;
            private set => this.RaiseAndSetIfChanged(ref _doorStateText, value);
        }

        public string EffectsText
        {
            get => _effectsText;
            private set => this.RaiseAndSetIfChanged(ref _effectsText, value);
        }

        public MainViewModel()
        {
            Activator = new ViewModelActivator();

            LoadCommand = ReactiveCommand.Create(LoadSimulator);
            QueryCapabilitiesCommand = ReactiveCommand.Create(QueryCapabilities);
            RefreshSnapshotCommand = ReactiveCommand.Create(RefreshSnapshot);
            DoorOpenCommand = ReactiveCommand.Create(() => PulseAction("DoorOpen"));
            DoorCloseCommand = ReactiveCommand.Create(() => PulseAction("DoorClose"));
            ResetCommand = ReactiveCommand.Create(() => PulseAction("Reset"));
            RpcDoorOpenCommand = ReactiveCommand.Create(() => SendRpc("simulator.door.open"));
            RpcDoorCloseCommand = ReactiveCommand.Create(() => SendRpc("simulator.door.close"));
            SetGenericDoCommand = ReactiveCommand.Create(
                () => SetGenericIo("do", GenericDoChannel, GenericDoValue)
            );
            SetGenericDiCommand = ReactiveCommand.Create(
                () => SetGenericIo("di", GenericDiChannel, GenericDiValue)
            );
            SetGenericAdCommand = ReactiveCommand.Create(
                () => SetGenericIo("ad", GenericAdChannel, GenericAdValue)
            );
            ToggleEffectCommand = ReactiveCommand.Create<string>(ToggleEffect);

            this.WhenActivated(disposables =>
            {
                LoadSimulator();

                Observable
                    .Interval(TimeSpan.FromMilliseconds(50))
                    .ObserveOn(RxApp.MainThreadScheduler)
                    .Subscribe(_ => IODeviceController.Update())
                    .DisposeWith(disposables);

                Observable
                    .Interval(TimeSpan.FromMilliseconds(250))
                    .ObserveOn(RxApp.MainThreadScheduler)
                    .Subscribe(_ => RefreshSnapshot())
                    .DisposeWith(disposables);

                Disposable
                    .Create(() =>
                    {
                        if (_simulator is not null && _eventHandlerId >= 0)
                        {
                            _simulator.UnbindPluginEvent(_eventHandlerId);
                        }

                        _eventHandlerId = -1;
                        _simulator = null;
                        IODeviceController.Unload();
                    })
                    .DisposeWith(disposables);
            });
        }

        private void LoadSimulator()
        {
            if (_simulator is not null)
            {
                Status = "Simulator already loaded";
                return;
            }

            try
            {
                IODeviceController.Load();
                _simulator = IODeviceController.GetIODevice("Simulator");
                _eventHandlerId = _simulator.BindPluginEvent(string.Empty, OnPluginEvent);
                Status =
                    _eventHandlerId >= 0
                        ? "Simulator loaded"
                        : "Simulator loaded, event binding unavailable";
                QueryCapabilities();
                RefreshSnapshot();
            }
            catch (Exception ex)
            {
                Status = "Load failed: " + ex.Message;
                AppendLog(Status);
            }
        }

        private void QueryCapabilities()
        {
            if (!TryGetSimulator(out var simulator))
            {
                return;
            }

            try
            {
                CapabilitiesJson = FormatJson(simulator.QueryPluginCapabilities(1000));
                Status = "Capabilities refreshed";
            }
            catch (Exception ex)
            {
                Status = "Capabilities failed: " + ex.Message;
                AppendLog(Status);
            }
        }

        private void RefreshSnapshot()
        {
            if (!TryGetSimulator(out var simulator))
            {
                return;
            }

            try
            {
                var response = simulator.SendPluginRequest("simulator.snapshot", "{}", 250);
                SnapshotJson = FormatJson(response);
                ApplySnapshot(response);
                IoJson = FormatJson(
                    simulator.SendPluginRequest("simulator.io.snapshot", "{}", 250)
                );
            }
            catch (Exception ex)
            {
                Status = "Snapshot failed: " + ex.Message;
            }
        }

        private void SendRpc(string topic)
        {
            if (!TryGetSimulator(out var simulator))
            {
                return;
            }

            try
            {
                var response = simulator.SendPluginRequest(topic, "{}", 1000);
                AppendLog($"RPC {topic}: {response}");
                RefreshSnapshot();
            }
            catch (Exception ex)
            {
                Status = $"RPC {topic} failed: {ex.Message}";
                AppendLog(Status);
            }
        }

        private void PulseAction(string actionName)
        {
            if (!TryGetSimulator(out var simulator))
            {
                return;
            }

            try
            {
                simulator.SetDO(actionName, 1, true);
                simulator.DOImmediate();
                simulator.SetDO(actionName, 0, true);
                simulator.DOImmediate();
                Status = $"DO pulse sent: {actionName}";
                AppendLog(Status);
            }
            catch (Exception ex)
            {
                Status = $"DO {actionName} failed: {ex.Message}";
                AppendLog(Status);
            }
        }

        private void ToggleEffect(string effectName)
        {
            if (string.IsNullOrWhiteSpace(effectName) || !TryGetSimulator(out var simulator))
            {
                return;
            }

            var nextValue = !_effects.TryGetValue(effectName, out var current) || !current;
            try
            {
                simulator.SetDO(effectName, nextValue ? 1 : 0, true);
                simulator.DOImmediate();
                Status = $"Effect {effectName}: {(nextValue ? "on" : "off")}";
                AppendLog(Status);
                RefreshSnapshot();
            }
            catch (Exception ex)
            {
                Status = $"Effect {effectName} failed: {ex.Message}";
                AppendLog(Status);
            }
        }

        private void SetGenericIo(string kind, string channelText, string valueText)
        {
            if (!TryGetSimulator(out var simulator))
            {
                return;
            }

            if (
                !int.TryParse(channelText, out var channel)
                || !int.TryParse(valueText, out var value)
            )
            {
                Status = "Generic IO channel/value must be numeric";
                AppendLog(Status);
                return;
            }

            try
            {
                var payload = JsonSerializer.Serialize(
                    new
                    {
                        kind,
                        channel,
                        value
                    }
                );
                simulator.SendPluginRequest("simulator.io.set", payload, 1000);
                Status = $"{kind.ToUpperInvariant()}[{channel}] = {value}";
                AppendLog(Status);
                RefreshSnapshot();
            }
            catch (Exception ex)
            {
                Status = $"Generic IO set failed: {ex.Message}";
                AppendLog(Status);
            }
        }

        private bool TryGetSimulator(out IODevice simulator)
        {
            if (_simulator is null)
            {
                simulator = null!;
                Status = "Simulator is not loaded";
                return false;
            }

            simulator = _simulator;
            return true;
        }

        private void OnPluginEvent(string channelName, byte[] payload)
        {
            var text = payload.Length == 0 ? string.Empty : Encoding.UTF8.GetString(payload);
            RxApp.MainThreadScheduler.Schedule(
                Unit.Default,
                (_, _) =>
                {
                    AppendLog($"{channelName}: {text}");
                    return Disposable.Empty;
                }
            );
        }

        private void ApplySnapshot(string json)
        {
            if (string.IsNullOrWhiteSpace(json))
            {
                return;
            }

            try
            {
                using var document = JsonDocument.Parse(json);
                var snapshot = GetPayloadElement(document.RootElement);

                if (snapshot.TryGetProperty("door", out var door))
                {
                    DoorPositionPercent = TryGetDouble(door, "position_percent");
                    _doorAngle = TryGetDouble(door, "angle");
                    this.RaisePropertyChanged(nameof(DoorPositionText));

                    var state =
                        door.TryGetProperty("opening", out var opening) && opening.GetBoolean()
                            ? "opening"
                            : door.TryGetProperty("closing", out var closing)
                            && closing.GetBoolean()
                                ? "closing"
                                : door.TryGetProperty("opened", out var opened)
                                && opened.GetBoolean()
                                    ? "opened"
                                    : door.TryGetProperty("closed", out var closed)
                                    && closed.GetBoolean()
                                        ? "closed"
                                        : "unknown";
                    DoorStateText = $"Door: {state}";
                }

                if (snapshot.TryGetProperty("effects", out var effects))
                {
                    _effects.Clear();
                    foreach (var effect in effects.EnumerateObject())
                    {
                        _effects[ToTitleCase(effect.Name)] = effect.Value.GetInt32() != 0;
                    }

                    EffectsText =
                        "Effects: "
                        + string.Join(
                            ", ",
                            _effects.Select(pair => $"{pair.Key}={(pair.Value ? "on" : "off")}")
                        );
                }
            }
            catch (JsonException)
            {
                DoorStateText = "Door: invalid snapshot";
            }
        }

        private static JsonElement GetPayloadElement(JsonElement root)
        {
            return
                root.ValueKind == JsonValueKind.Object
                && root.TryGetProperty("payload", out var payload)
                ? payload
                : root;
        }

        private static double TryGetDouble(JsonElement element, string propertyName)
        {
            return
                element.TryGetProperty(propertyName, out var value)
                && value.TryGetDouble(out var number)
                ? number
                : 0;
        }

        private static string ToTitleCase(string value)
        {
            return string.IsNullOrEmpty(value)
                ? value
                : char.ToUpperInvariant(value[0]) + value[1..];
        }

        private static string FormatJson(string json)
        {
            if (string.IsNullOrWhiteSpace(json))
            {
                return string.Empty;
            }

            try
            {
                using var document = JsonDocument.Parse(json);
                return JsonSerializer.Serialize(
                    document.RootElement,
                    new JsonSerializerOptions { WriteIndented = true }
                );
            }
            catch (JsonException)
            {
                return json;
            }
        }

        private void AppendLog(string message)
        {
            var line = $"[{DateTime.Now:HH:mm:ss.fff}] {message}";
            EventLog = string.IsNullOrWhiteSpace(EventLog)
                ? line
                : line + Environment.NewLine + EventLog;
        }
    }
}
