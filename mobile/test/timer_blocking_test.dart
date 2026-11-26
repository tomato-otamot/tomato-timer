import 'package:app_blocker/app_blocker.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tomato_app/app_selection.dart';
import 'package:tomato_app/timer_blocking.dart';

void main() {
  final now = DateTime.utc(2026, 11, 26, 12);

  test('running timer blocks the saved selection until its end time', () async {
    final gate = FakeTimerGate();
    final controller = TimerBlockingController(
      selection: FakeSelection(
        const AppSelection(selectAll: false, identifiers: ['example.video']),
      ),
      gate: gate,
      now: () => now,
    );
    addTearDown(controller.dispose);
    final end = now.add(const Duration(minutes: 25));

    await controller.apply(TomatoTimerState.running(end, now));

    expect(gate.selection?.identifiers, ['example.video']);
    expect(gate.endTime, end);
    expect(gate.stops, 0);
  });

  test('stopped or expired timer unblocks apps', () async {
    final gate = FakeTimerGate();
    final controller = TimerBlockingController(
      selection: FakeSelection(
        const AppSelection(selectAll: true, identifiers: []),
      ),
      gate: gate,
      now: () => now,
    );
    addTearDown(controller.dispose);

    await controller.apply(
      TomatoTimerState.running(now.subtract(const Duration(seconds: 1)), now),
    );
    await controller.apply(const TomatoTimerState.stopped());

    expect(gate.selection, isNull);
    expect(gate.stops, 2);
  });

  test('older snapshots cannot override newer timer state', () async {
    final gate = FakeTimerGate();
    final controller = TimerBlockingController(
      selection: FakeSelection(
        const AppSelection(selectAll: true, identifiers: []),
      ),
      gate: gate,
      now: () => now,
    );
    addTearDown(controller.dispose);

    await controller.apply(
      TomatoTimerState.stopped(now.add(const Duration(seconds: 2))),
    );
    await controller.apply(
      TomatoTimerState.running(
        now.add(const Duration(minutes: 25)),
        now.add(const Duration(seconds: 1)),
      ),
    );

    expect(gate.stops, 1);
    expect(gate.selection, isNull);
  });
}

class FakeTimerGate implements TimerBlockingGate {
  AppSelection? selection;
  DateTime? endTime;
  int stops = 0;

  @override
  Future<void> start(AppSelection value, DateTime end) async {
    selection = value;
    endTime = end;
  }

  @override
  Future<void> stop() async {
    stops++;
    selection = null;
    endTime = null;
  }
}

class FakeSelection implements AppSelectionService {
  FakeSelection(this.value);
  AppSelection value;

  @override
  Future<AppSelection> loadSelection() async => value;

  @override
  Future<List<AppInfo>> loadApps() => throw UnimplementedError();

  @override
  Future<AppPickerKind> preparePicker() => throw UnimplementedError();

  @override
  Future<void> saveAll() => throw UnimplementedError();

  @override
  Future<void> saveApps(List<String> identifiers) => throw UnimplementedError();
}
