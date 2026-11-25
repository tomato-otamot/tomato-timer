import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:tomato_app/registration.dart';

void main() {
  final grant = PairingGrant('s' * 20, 'T' * 43);
  test('encrypted payload matches board framing and server confirmation gates success', () async {
    var checked = false;
    await registerTomato(
      begin: () async => grant,
      deliver: (packet) async {
        expect(packet.first, 2);
        expect(ascii.decode(packet.sublist(1)), grant.id + grant.ticket);
        return true;
      },
      confirmed: () async => checked = true,
      cancel: (_) => fail('unexpected cancel'),
      active: () => true,
    );
    expect(checked, isTrue);
  });
  test(
    'BLE queue acknowledgement without ownership times out and cancels',
    () async {
      String? cancelled;
      await expectLater(
        registerTomato(
          begin: () async => grant,
          deliver: (_) async => true,
          confirmed: () async => false,
          cancel: (id) async => cancelled = id,
          active: () => true,
          wait: Duration.zero,
        ),
        throwsA(isA<RegistrationProblem>()),
      );
      expect(cancelled, grant.id);
    },
  );
  test(
    'closing setup before begin returns cancels without sending the ticket',
    () async {
      String? cancelled;
      await registerTomato(
        begin: () async => grant,
        deliver: (_) => fail('unexpected send'),
        confirmed: () => fail('unexpected read'),
        cancel: (id) async => cancelled = id,
        active: () => false,
      );
      expect(cancelled, grant.id);
    },
  );
}
