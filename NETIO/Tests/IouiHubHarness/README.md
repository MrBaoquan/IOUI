# IouiHubHarness

Build with `dotnet build .\IouiHubHarness.csproj -c Release`.

Run the receiver and sender as separate processes. The sender is configured with the receiver as a remote and writes a `_hub` envelope. Expected receiver lines include `RECEIVED in hub-smoke` and `netio.frame.in` with `payload:hub-smoke`.
