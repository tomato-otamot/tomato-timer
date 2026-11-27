import 'dart:async';
import 'dart:typed_data';

import 'package:material_ui/material_ui.dart';

import 'wifi_protocol.dart';

class WifiSetupForm extends StatefulWidget {
  const WifiSetupForm({
    super.key,
    required this.request,
    required this.onLost,
    this.onRegister,
    this.scanNetworks,
  });
  final VoidCallback? onRegister;
  final Future<List<String>> Function()? scanNetworks;
  final Future<WifiReport> Function(Uint8List) request;
  final VoidCallback onLost;

  @override
  State<WifiSetupForm> createState() => _WifiSetupFormState();
}

class _WifiSetupFormState extends State<WifiSetupForm> {
  final name = TextEditingController(), password = TextEditingController();
  WifiReport? report;
  String? error;
  Timer? timer;
  bool sending = false;
  bool scanning = false;
  List<String> nearby = [];
  String? scanMessage;
  Future<void> scan() async {
    setState(() {
      scanning = true;
      nearby = [];
      scanMessage = null;
    });
    try {
      final names = await widget.scanNetworks!();
      if (!mounted) return;
      setState(() {
        nearby = names;
        if (names.isEmpty) scanMessage = 'No compatible networks found. Enter the name manually or scan again.';
      });
    } catch (_) {
      if (mounted) {
        setState(
          () => scanMessage =
              'Scan unavailable. Wait and retry, or enter the name manually.',
        );
      }
    } finally {
      if (mounted) setState(() => scanning = false);
    }
  }

  int revision = 0;

  @override
  void initState() {
    super.initState();
    unawaited(refresh(revision));
  }

  void again(int rev) {
    timer?.cancel();
    timer = Timer(const Duration(seconds: 2), () => refresh(rev));
  }

  Future<void> refresh(int rev) async {
    try {
      final result = await widget.request(Uint8List.fromList([0]));
      if (!mounted || rev != revision) return;
      setState(() => report = result);
      again(rev);
    } catch (_) {
      if (mounted && rev == revision) widget.onLost();
    }
  }

  Future<void> submit() async {
    final message = wifiInputError(name.text, password.text);
    setState(() => error = message);
    if (message != null || sending) return;
    final packet = wifiPacket(name.text, password.text);
    timer?.cancel();
    final rev = ++revision;
    setState(() => sending = true);
    try {
      final result = await widget.request(packet);
      if (!mounted) return;
      if (result.stage == WifiStage.joining) password.clear();
      setState(() {
        report = result;
        sending = false;
      });
      again(rev);
    } catch (_) {
      if (mounted) widget.onLost();
    }
  }

  @override
  void dispose() {
    timer?.cancel();
    name.dispose();
    password.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      const Text('Configure a 2.4 GHz Wi-Fi network'),
      if (widget.scanNetworks != null)
        OutlinedButton(
          onPressed: scanning || sending ? null : scan,
          child: Text(scanning ? 'Scanning…' : 'Find Wi-Fi networks'),
        ),
      if (scanMessage != null) Text(scanMessage!),
      for (final ssid in nearby)
        ListTile(
          title: Text(ssid),
          onTap: () => setState(() {
            if (name.text != ssid) password.clear();
            name.text = ssid;
            error = null;
            nearby = [];
          }),
        ),
      TextField(
        controller: name,
        decoration: const InputDecoration(labelText: 'Network name (SSID)'),
        autocorrect: false,
        enableSuggestions: false,
      ),
      TextField(
        controller: password,
        obscureText: true,
        autocorrect: false,
        enableSuggestions: false,
        decoration: const InputDecoration(labelText: 'Wi-Fi password'),
      ),
      if (error != null) Text(error!),
      FilledButton(
        onPressed:
            scanning ||
                sending ||
                report == null ||
                report!.stage == WifiStage.joining ||
                report!.stage == WifiStage.checking
            ? null
            : submit,
        child: const Text('Send Wi-Fi settings'),
      ),
      Text(report?.stage.label ?? 'Reading Wi-Fi status…'),
      if (report?.ip.isNotEmpty ?? false) Text('Device IP: ${report!.ip}'),
      if (!scanning &&
          !sending &&
          report?.stage == WifiStage.ready &&
          widget.onRegister != null)
        FilledButton(
          onPressed: widget.onRegister,
          child: const Text('Link Sauce Mode to my account'),
        ),
    ],
  );
}
