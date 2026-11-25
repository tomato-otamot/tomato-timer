import 'dart:convert';
import 'dart:typed_data';

String? wifiInputError(String ssid, String password) {
  if (ssid.isEmpty || utf8.encode(ssid).length > 32 || ssid.contains('\x00')) {
    return 'Enter a network name between 1 and 32 UTF-8 bytes.';
  }
  if (password.length < 8 ||
      password.length > 63 ||
      password.codeUnits.any((c) => c < 32 || c > 126)) {
    return 'Enter a Wi-Fi password of 8–63 printable ASCII characters.';
  }
  return null;
}

Uint8List wifiPacket(String ssid, String password) {
  if (wifiInputError(ssid, password) != null) {
    throw const FormatException('Invalid Wi-Fi configuration');
  }
  final name = utf8.encode(ssid);
  return Uint8List.fromList([
    1,
    name.length,
    ...name,
    ...ascii.encode(password),
  ]);
}

enum WifiStage {
  idle('idle', 'Ready to configure Wi-Fi.'),
  joining('joining', 'Joining Wi-Fi and requesting an IP address…'),
  waitingForTime(
    'waiting-for-time',
    'Wi-Fi connected. Waiting for network time before checking Firebase…',
  ),
  checking('checking', 'Wi-Fi connected. Checking Firebase over HTTPS…'),
  ready('ready', 'Wi-Fi connected. Firebase HTTPS reachable.'),
  notFound(
    'not-found',
    'Network not found. Check the SSID and 2.4 GHz coverage.',
  ),
  joinFailed(
    'join-failed',
    'Could not join Wi-Fi. Check the network name, password and router.',
  ),
  linkLost(
    'link-lost',
    'Wi-Fi connection lost. Reconnecting to the saved network.',
  ),
  unreachable(
    'backend-unreachable',
    'Wi-Fi connected, but Firebase HTTPS could not be verified. Check internet access and network time.',
  ),
  saveFailed(
    'save-failed',
    'Wi-Fi connected, but settings could not be saved. Retry setup.',
  ),
  busy(
    'busy',
    'A connection check is already running. Wait, then submit again.',
  ),
  invalid('invalid', 'The board rejected the Wi-Fi configuration.');

  const WifiStage(this.code, this.label);
  final String code, label;
}

class WifiReport {
  const WifiReport(this.stage, [this.ip = '']);
  final WifiStage stage;
  final String ip;

  static WifiReport parse(List<int> data) {
    final parts = ascii.decode(data).split('|');
    if (parts.length != 2 ||
        (parts[1].isNotEmpty &&
            !RegExp(r'^(\d{1,3}\.){3}\d{1,3}$').hasMatch(parts[1]))) {
      throw const FormatException('Invalid network status');
    }
    return WifiReport(
      WifiStage.values.firstWhere((s) => s.code == parts.first),
      parts[1],
    );
  }
}
