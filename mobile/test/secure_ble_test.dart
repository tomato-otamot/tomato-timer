import 'dart:typed_data';

import 'package:esp_prov_core/esp_prov_core.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tomato_app/secure_ble.dart';

// Simulates a service advertising the correct device ID but unable to speak
// the required security protocol. No post-handshake endpoint may be reached.
class WrongPeer implements ProvTransport {
  final calls = <String>[];
  @override
  Future<Uint8List> send(String endpoint, Uint8List request) async {
    calls.add(endpoint);
    return Uint8List(0); // default protobuf session = unauthenticated scheme 0
  }

  @override
  Set<String> get endpoints => {'prov-session', 'tomato-id'};
  @override
  Stream<void> get onDisconnected => const Stream.empty();
  @override
  Future<void> disconnect() async {}
}

void main() {
  const name = 'Tomato-012345ABCDEF';
  const payload = 'tomato:v1:$name:00112233445566778899AABBCCDDEEFF';
  test(
    'only exact Stage 03 labels and matching name + service are eligible',
    () {
      final qr = TomatoQr.parse(payload)!;
      expect(qr.id, name);
      expect(qr.matches(name, tomatoService), isTrue);
      expect(qr.matches('Tomato-012345ABCDE0', tomatoService), isFalse);
      expect(qr.matches(name, 'unrelated'), isFalse);
      for (final invalid in [
        null,
        '$payload\n',
        payload.substring(0, 61),
        payload.replaceFirst('v1', 'v0'),
        payload.replaceFirst('FF', 'XZ'),
      ]) {
        expect(TomatoQr.parse(invalid), isNull);
      }
    },
  );
  test(
    'matching advertising identity cannot bypass secure verification',
    () async {
      final peer = WrongPeer();
      await expectLater(
        TomatoQr.parse(payload)!.verify(peer),
        throwsA(isA<HandshakeFailed>()),
      );
      expect(peer.calls, ['prov-session']);
    },
  );
}
