import 'dart:async';

import 'package:app_blocker/app_blocker.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tomato_app/app_selection.dart';
import 'package:tomato_app/device_home.dart';
import 'package:tomato_app/secure_connect_screen.dart';

void main() {
  testWidgets('app selection is not shown on iOS', (tester) async {
    debugDefaultTargetPlatformOverride = TargetPlatform.iOS;
    addTearDown(() => debugDefaultTargetPlatformOverride = null);
    await tester.pumpWidget(
      MaterialApp(
        home: DeviceHome(
          loadLink: () async => null,
          logout: () {},
          appSelectionService: FakeAppSelectionService(),
        ),
      ),
    );
    await tester.pumpAndSettle();

    expect(find.text('Set up your Sauce Mode'), findsOneWidget);
    expect(find.text('Choose apps to block'), findsNothing);
  });

  testWidgets('unlinked home saves Select all as a setting', (tester) async {
    final selection = FakeAppSelectionService();
    await tester.pumpWidget(
      MaterialApp(
        home: DeviceHome(
          loadLink: () async => null,
          logout: () {},
          appSelectionService: selection,
        ),
      ),
    );
    await tester.pumpAndSettle();

    expect(find.text('Set up your Sauce Mode'), findsOneWidget);
    await tester.tap(find.text('Choose apps to block'));
    await tester.pumpAndSettle();
    expect(find.text('Select all'), findsOneWidget);
    await tester.tap(find.text('Select all'));
    await tester.pumpAndSettle();

    expect(selection.saved.selectAll, isTrue);
    expect(find.text('Apps to block: All apps'), findsOneWidget);
  });

  testWidgets('app picker saves selected apps without applying a block', (
    tester,
  ) async {
    final selection = FakeAppSelectionService();
    await tester.pumpWidget(
      MaterialApp(
        home: DeviceHome(
          loadLink: () async => null,
          logout: () {},
          appSelectionService: selection,
        ),
      ),
    );
    await tester.pumpAndSettle();

    await tester.tap(find.text('Choose apps to block'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Maps'));
    await tester.tap(find.text('Save selection'));
    await tester.pumpAndSettle();

    expect(selection.saved.identifiers, ['example.maps']);
    expect(find.text('Apps to block: 1 selected'), findsOneWidget);
  });

  testWidgets('linked Android user can choose blocked apps in Settings', (
    tester,
  ) async {
    final selection = FakeAppSelectionService();
    await tester.pumpWidget(
      MaterialApp(
        home: DeviceHome(
          loadLink: () async => 'Tomato-20500D34D174',
          logout: () {},
          appSelectionService: selection,
        ),
      ),
    );
    await tester.pumpAndSettle();

    expect(find.text('Choose apps to block'), findsNothing);
    await tester.tap(find.text('Settings'));
    await tester.pumpAndSettle();
    expect(find.text('Choose apps to block'), findsOneWidget);

    await tester.tap(find.text('Choose apps to block'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Maps'));
    await tester.tap(find.text('Save selection'));
    await tester.pumpAndSettle();

    expect(selection.saved.identifiers, ['example.maps']);
    expect(find.text('Apps to block: 1 selected'), findsOneWidget);
  });

  testWidgets('unlink can be cancelled, then confirmed to restart onboarding', (
    tester,
  ) async {
    String? id = 'Tomato-20500D34D174';
    await tester.pumpWidget(
      MaterialApp(
        home: DeviceHome(
          loadLink: () async => id,
          logout: () {},
          unlink: (displayed) async {
            expect(displayed, id);
            id = null;
          },
        ),
      ),
    );
    await tester.pumpAndSettle();
    for (final label in [
      'Settings',
      'Unlink Sauce Mode',
      'Cancel',
      'Unlink Sauce Mode',
      'Unlink',
    ]) {
      await tester.tap(find.text(label));
      await tester.pumpAndSettle();
    }
    expect(find.text('Set up your Sauce Mode'), findsOneWidget);
  });
  Future<void> open(WidgetTester tester, Future<String?> Function() read) =>
      tester.pumpWidget(
        MaterialApp(
          home: DeviceHome(loadLink: read, logout: () {}),
        ),
      );

  Future<void> tap(WidgetTester tester, String text) async {
    final target = find.text(text);
    await tester.ensureVisible(target);
    await tester.tap(target);
    await tester.pumpAndSettle();
  }

  testWidgets('linked Sauce Mode can change Wi-Fi from Settings', (tester) async {
    const id = 'Tomato-20500D34D174';
    await open(tester, () async => id);
    await tester.pumpAndSettle();
    await tap(tester, 'Settings');
    await tap(tester, 'Change Wi-Fi');

    final screen = find.byType(SecureConnectScreen);
    expect(tester.widget<SecureConnectScreen>(screen).expectedDeviceId, id);
    Navigator.of(tester.element(screen)).pop();
    await tester.pumpAndSettle();
    expect(find.text('Linked Sauce Mode: $id'), findsOneWidget);
  });

  testWidgets('returning from real setup refreshes a previously missing link', (
    tester,
  ) async {
    String? serverLink;
    await open(tester, () async => serverLink);
    await tester.pumpAndSettle();
    await tap(tester, 'Set up your Sauce Mode');
    serverLink = 'Tomato-20500D34D174';
    Navigator.of(tester.element(find.byType(SecureConnectScreen))).pop();
    await tester.pumpAndSettle();
    expect(find.text('Your activities'), findsOneWidget);
    expect(find.text('Set up your Sauce Mode'), findsNothing);
    await tap(tester, 'Settings');
    expect(find.text('Linked Sauce Mode: $serverLink'), findsOneWidget);
  });

  testWidgets(
    'failed lookup is not an unregistered device; retry resolves the link',
    (tester) async {
      final pending = Completer<String?>();
      var calls = 0;
      await open(
        tester,
        () => ++calls == 1 ? pending.future : Future.value('demo-42'),
      );
      expect(find.byType(CircularProgressIndicator), findsOneWidget);
      pending.completeError(StateError('unavailable'));
      await tester.pumpAndSettle();
      expect(find.text('Could not check your device link.'), findsOneWidget);
      expect(find.text('Set up your Sauce Mode'), findsNothing);
      await tap(tester, 'Retry');
      expect(find.text('Your activities'), findsOneWidget);
      await tap(tester, 'Statistics');
      expect(find.text('Your statistics'), findsOneWidget);
      await tap(tester, 'Settings');
      expect(find.text('Linked Sauce Mode: demo-42'), findsOneWidget);
      expect(calls, 2);
    },
  );

  testWidgets(
    'unlinked account can preview failure, retry and finish without claiming',
    (tester) async {
      final selection = FakeAppSelectionService();
      await tester.pumpWidget(
        MaterialApp(
          home: DeviceHome(
            loadLink: () async => null,
            logout: () {},
            appSelectionService: selection,
          ),
        ),
      );
      await tester.pumpAndSettle();
      await tap(tester, 'Preview demo setup');
      expect(find.text('Choose apps to block'), findsOneWidget);
      for (final action in [
        'Start discovery',
        'Select demo Sauce Mode',
        'Continue',
        'Use demo Wi-Fi',
        'Simulate failure',
      ]) {
        await tap(tester, action);
      }
      expect(find.text('Setup failed'), findsOneWidget);
      await tap(tester, 'Retry');
      expect(find.text('Completing registration'), findsOneWidget);
      await tap(tester, 'Simulate success');
      expect(find.text('Setup successful'), findsOneWidget);
      expect(find.text('Choose apps to block'), findsOneWidget);
      await tap(tester, 'Done');
      expect(find.text('Welcome to Sauce Mode'), findsOneWidget);
    },
  );

  testWidgets(
    'system back retraces steps; cancel and initial back return to welcome',
    (tester) async {
      await open(tester, () async => null);
      await tester.pumpAndSettle();
      for (final action in [
        'Preview demo setup',
        'Start discovery',
        'Select demo Sauce Mode',
      ]) {
        await tap(tester, action);
      }
      await tester.binding.handlePopRoute();
      await tester.pumpAndSettle();
      expect(find.text('Discover or scan device'), findsOneWidget);
      await tap(tester, 'Cancel');
      await tap(tester, 'Preview demo setup');
      expect(find.text('Add Sauce Mode'), findsOneWidget);
      await tester.binding.handlePopRoute();
      await tester.pumpAndSettle();
      expect(find.text('Welcome to Sauce Mode'), findsOneWidget);
    },
  );
}

class FakeAppSelectionService implements AppSelectionService {
  AppSelection saved = const AppSelection(selectAll: false, identifiers: []);

  @override
  Future<AppSelection> loadSelection() async => saved;

  @override
  Future<AppPickerKind> preparePicker() async => AppPickerKind.installedApps;

  @override
  Future<List<AppInfo>> loadApps() async => const [
    AppInfo(packageName: 'example.maps', appName: 'Maps'),
    AppInfo(packageName: 'example.video', appName: 'Video'),
  ];

  @override
  Future<void> saveAll() async {
    saved = const AppSelection(selectAll: true, identifiers: []);
  }

  @override
  Future<void> saveApps(List<String> identifiers) async {
    saved = AppSelection(selectAll: false, identifiers: identifiers);
  }
}
