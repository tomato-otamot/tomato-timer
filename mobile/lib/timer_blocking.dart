import 'dart:async';

import 'package:app_blocker/app_blocker.dart';
import 'package:cloud_firestore/cloud_firestore.dart';
import 'package:tomato_timer_deadline/tomato_timer_deadline.dart';

import 'app_selection.dart';

class TomatoTimerState {
  const TomatoTimerState.stopped([this.updatedAt]) : endTime = null;
  const TomatoTimerState.running(this.endTime, this.updatedAt);

  final DateTime? endTime;
  final DateTime? updatedAt;

  bool get running => endTime != null;

  factory TomatoTimerState.fromFirestore(Map<String, dynamic>? data) {
    if (data == null || data['state'] != 'running') {
      return TomatoTimerState.stopped(_date(data?['updatedAt']));
    }
    final end = _date(data['endsAt']);
    if (end == null) return const TomatoTimerState.stopped();
    return TomatoTimerState.running(end, _date(data['updatedAt']));
  }

  static DateTime? _date(Object? value) => switch (value) {
    Timestamp timestamp => timestamp.toDate(),
    DateTime date => date,
    _ => null,
  };
}

abstract class TimerBlockingGate {
  Future<void> start(AppSelection selection, DateTime endTime);
  Future<void> stop();
}

class AndroidTimerBlockingGate implements TimerBlockingGate {
  AndroidTimerBlockingGate({AppBlocker? blocker})
    : blocker = blocker ?? AppBlocker.instance;

  final AppBlocker blocker;

  @override
  Future<void> start(AppSelection selection, DateTime endTime) async {
    if (selection.selectAll) {
      await blocker.blockAll();
    } else if (selection.identifiers.isNotEmpty) {
      await blocker.blockApps(selection.identifiers);
    } else {
      await stop();
      return;
    }
    try {
      await TomatoTimerDeadline.schedule(endTime);
    } catch (_) {
      await blocker.unblockAll();
      rethrow;
    }
  }

  @override
  Future<void> stop() async {
    try {
      await blocker.unblockAll();
    } finally {
      await TomatoTimerDeadline.cancel();
    }
  }
}

class TimerBlockingController {
  TimerBlockingController({
    AppSelectionService? selection,
    TimerBlockingGate? gate,
    DateTime Function()? now,
    this.scheduleForegroundDeadline = true,
  }) : selection = selection ?? PluginAppSelectionService(),
       gate = gate ?? AndroidTimerBlockingGate(),
       now = now ?? DateTime.now;

  final AppSelectionService selection;
  final TimerBlockingGate gate;
  final DateTime Function() now;
  final bool scheduleForegroundDeadline;
  Future<void> _pending = Future.value();
  Timer? _foregroundDeadline;
  DateTime? _latestUpdate;

  Future<void> apply(TomatoTimerState state) {
    final operation = _pending.then((_) => _apply(state));
    _pending = operation.catchError((_) {});
    return operation;
  }

  Future<void> _apply(TomatoTimerState state) async {
    final revision = state.updatedAt;
    if (revision != null && _latestUpdate != null && revision.isBefore(_latestUpdate!)) return;
    if (revision != null) _latestUpdate = revision;
    _foregroundDeadline?.cancel();
    final end = state.endTime;
    if (end == null || !end.isAfter(now())) {
      await gate.stop();
      return;
    }
    await gate.start(await selection.loadSelection(), end);
    final delay = end.difference(now());
    if (scheduleForegroundDeadline && !delay.isNegative) {
      _foregroundDeadline = Timer(delay, () => apply(const TomatoTimerState.stopped()));
    }
  }

  void dispose() => _foregroundDeadline?.cancel();
}
