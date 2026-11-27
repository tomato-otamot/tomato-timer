import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';

import 'package:esp_prov_ble_universal/esp_prov_ble_universal.dart';
import 'package:esp_prov_core/esp_prov_core.dart';
import 'package:universal_ble/universal_ble.dart';

import 'wifi_protocol.dart';

const tomatoService = '809af100-851c-4f02-973b-cdcaf0000001';

class TomatoQr {
  const TomatoQr._(this.id, this._password);
  final String id, _password;

  static TomatoQr? parse(String? text) {
    if (text == null || text.length != 62) return null;
    final match = RegExp(r'^tomato:v1:(Tomato-[A-F0-9]{12}):([A-F0-9]{32})$')
        .firstMatch(text);
    return match == null ? null : TomatoQr._(match[1]!, match[2]!);
  }

  bool matches(String name, String uuid) =>
      id == name && uuid.toLowerCase() == tomatoService;

  Future<Security2> verify(ProvTransport link) async {
    // No negotiation or fallback to Security 0/1 or legacy fixed GCM nonce.
    final scheme = Security2(
      username: id,
      password: _password,
      patchVersion: 1,
    );
    await scheme.handshake(link);
    final query = await scheme.encrypt(Uint8List.fromList(ascii.encode('id')));
    final answer = await scheme.decrypt(await link.send('tomato-id', query));
    if (ascii.decode(answer) != id) {
      throw const HandshakeFailed('Identity mismatch');
    }
    return scheme;
  }
}

class BleProblem implements Exception {
  const BleProblem(this.message);
  final String message;
}

/// Owns just one scan and connection attempt. Closing it invalidates all
/// pending work; late connection completions are immediately disconnected.
class TomatoBleAttempt {
  final ProvScanner scanner;
  TomatoBleAttempt({this.scanner = const UniversalBleScanner()});

  bool _closed = false;
  StreamIterator<DiscoveredDevice>? _scan;
  ProvTransport? _link;
  Security2? _session;
  bool get verified => !_closed && _session != null;
  final _wifiQueue = SerialQueue();
  Future<List<String>> nearbyNetworks() async {
    for (var i = 0; i < 25; i++) {
      final data = await _exchange(Uint8List.fromList([i == 0 ? 3 : 4]));
      if (data.length == 1 && data.first == 0) {
        await Future<void>.delayed(const Duration(milliseconds: 500));
        continue;
      }
      if (data.isEmpty || data.first != 1) break;
      final names = <String>[];
      for (var p = 1; p < data.length;) {
        final n = data[p++];
        if (n == 0 || n > 32 || p + n > data.length) {
          throw const FormatException();
        }
        try {
          names.add(utf8.decode(data.sublist(p, p + n)));
        } on FormatException {
          /* manual entry accepts only UTF-8 */
        }
        p += n;
      }
      return names;
    }
    throw const BleProblem('Scan unavailable');
  }

  Future<WifiReport> wifiRequest(Uint8List body) async =>
      WifiReport.parse(await _exchange(body));
  Future<bool> deliverGrant(Uint8List body) async =>
      ascii.decode(await _exchange(body)) == 'queued|';
  Future<Uint8List> _exchange(Uint8List body) => _wifiQueue.run(() async {
    final session = _session;
    final link = _link;
    try {
      if (!verified || session == null || link == null) {
        throw const DeviceDisconnected();
      }
      final cipher = await session.encrypt(body);
      final response = await link
          .send('tomato-wifi', cipher)
          .timeout(const Duration(seconds: 10));
      return await session.decrypt(response);
    } catch (_) {
      // A lost write/read may have advanced only one side's GCM counter.
      await close();
      rethrow;
    } finally {
      body.fillRange(0, body.length, 0);
    }
  });
  StreamSubscription<void>? _dropped;
  void _check() {
    if (_closed) throw const DeviceDisconnected();
  }

  Future<void> connect(
    TomatoQr qr,
    void Function(String) progress,
    void Function() lost,
  ) async {
    try {
      await UniversalBle.requestPermissions();
    } catch (_) {
      throw const BleProblem(
        'Allow Nearby devices in Android app permissions, then retry.',
      );
    }
    _check();
    if (await UniversalBle.getBluetoothAvailabilityState() !=
        AvailabilityState.poweredOn) {
      throw const BleProblem('Turn Bluetooth on, then retry.');
    }
    _check();
    progress('Searching for ${qr.id}…');
    final scan = StreamIterator(scanner.scan(namePrefix: 'Tomato-'));
    _scan = scan;
    Future<DiscoveredDevice> find() async {
      while (await scan.moveNext()) {
        final d = scan.current;
        if (qr.matches(d.name, d.serviceUuid)) return d;
      }
      throw const DeviceDisconnected();
    }

    late DiscoveredDevice device;
    try {
      device = await find().timeout(
        const Duration(seconds: 20),
        onTimeout: () => throw const BleProblem(
          'Matching Sauce Mode not found. Check power and Bluetooth.',
        ),
      );
    } finally {
      await scan.cancel();
      _scan = null;
    }
    _check();
    progress('Connecting to ${qr.id}…');
    final link = await device.connect();
    if (_closed) {
      await link.disconnect();
      throw const DeviceDisconnected();
    }
    _link = link;
    _dropped = link.onDisconnected.listen((_) {
      if (!_closed) lost();
    });
    if (link is! UniversalBleTransport ||
        link.serviceUuid != tomatoService ||
        !link.endpoints.containsAll({'prov-session', 'tomato-id'})) {
      throw const BleProblem(
        'Unexpected BLE service. Check the firmware and scan again.',
      );
    }
    progress('Verifying the QR proof and device ID…');
    final verifiedSession = await qr
        .verify(link)
        .timeout(const Duration(seconds: 30));
    _check();
    _session = verifiedSession;
  }

  Future<void> close() async {
    if (_closed) return;
    _closed = true;
    _session = null;
    // The physical link may already be gone.
    try {
      await _dropped?.cancel();
    } finally {
      try {
        await _scan?.cancel();
      } finally {
        try {
          await _link?.disconnect();
        } on Object {
          /* already disconnected */
        }
      }
    }
  }
}
