import 'dart:typed_data';

import 'package:esp_prov_core/esp_prov_core.dart';

import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tomato_app/secure_ble.dart';
import 'package:tomato_app/wifi_protocol.dart';
import 'package:tomato_app/wifi_setup_form.dart';

void main() {
  testWidgets(
    'selecting a nearby network fills the name without sending credentials',
    (tester) async {
      final writes = <List<int>>[];
      await tester.pumpWidget(
        MaterialApp(
          home: Scaffold(
            body: WifiSetupForm(
              scanNetworks: () async => ['Café Wi-Fi'],
              request: (data) async {
                writes.add([...data]);
                return const WifiReport(WifiStage.idle);
              },
              onLost: () => fail('unexpected loss'),
            ),
          ),
        ),
      );
      await tester.pump();
      await tester.tap(find.text('Find Wi-Fi networks'));
      await tester.pump();
      await tester.tap(find.text('Café Wi-Fi'));
      await tester.pump();
      expect(
        tester.widget<TextField>(find.byType(TextField).first).controller!.text,
        'Café Wi-Fi',
      );
      expect(writes, [
        [0],
      ]);
      await tester.pumpWidget(const SizedBox());
    },
  );
  test('clock sync pending keeps the IP and is not an HTTPS failure', () {
    final report = WifiReport.parse('waiting-for-time|10.67.182.246'.codeUnits);
    expect(report.stage, WifiStage.waitingForTime);
    expect(report.ip, '10.67.182.246');
  });
  test('wire encoding preserves exact SSID bytes and password spaces', () {
    expect(wifiPacket('é', ' 1234567'), [
      1,
      2,
      195,
      169,
      32,
      49,
      50,
      51,
      52,
      53,
      54,
      55,
    ]);
    expect(wifiInputError('é' * 17, ' 1234567'), isNotNull);
    expect(wifiInputError('home', '1234567'), isNotNull);
    expect(wifiInputError('home', 'p' * 63), isNull);
    expect(wifiInputError('home', 'p' * 64), isNotNull);
  });
  test('network request requires a verified secure session', () async {
    final attempt = TomatoBleAttempt();
    await expectLater(
      attempt.wifiRequest(wifiPacket('home', 'test1234')),
      throwsA(isA<DeviceDisconnected>()),
    );
    expect(attempt.verified, isFalse);
  });
  testWidgets(
    'invalid credentials stay local; accepted request clears password and reports backend separately',
    (tester) async {
      final sent = <List<int>>[];
      Future<WifiReport> request(Uint8List data) async {
        sent.add([...data]);
        if (data.first == 1) return const WifiReport(WifiStage.joining);
        return sent.length == 1
            ? const WifiReport(WifiStage.idle)
            : WifiReport.parse('backend-unreachable|192.168.1.2'.codeUnits);
      }

      await tester.pumpWidget(
        MaterialApp(
          home: Scaffold(
            body: WifiSetupForm(
              request: request,
              onLost: () => fail('unexpected loss'),
            ),
          ),
        ),
      );
      await tester.pump();
      final send = find.text('Send Wi-Fi settings');
      await tester.tap(send);
      await tester.pump();
      expect(sent.length, 1);
      await tester.enterText(find.byType(TextField).first, 'home');
      await tester.enterText(find.byType(TextField).last, 'test1234');
      await tester.tap(send);
      await tester.pump();
      expect(sent.last, wifiPacket('home', 'test1234'));
      expect(
        tester.widget<TextField>(find.byType(TextField).last).controller!.text,
        isEmpty,
      );
      await tester.pump(const Duration(seconds: 2));
      await tester.pump();
      expect(find.text('Device IP: 192.168.1.2'), findsOneWidget);
      expect(find.text(WifiStage.unreachable.label), findsOneWidget);
      expect(
        tester.widget<FilledButton>(find.byType(FilledButton)).onPressed,
        isNotNull,
      );
      await tester.pumpWidget(const SizedBox());
    },
  );
}
