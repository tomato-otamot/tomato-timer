import 'package:flutter/services.dart';

class TomatoTimerDeadline {
  static const _channel = MethodChannel('tomato/timer_deadline');

  static Future<void> schedule(DateTime endTime) => _channel.invokeMethod(
    'schedule',
    {'endAtMillis': endTime.millisecondsSinceEpoch},
  );

  static Future<void> cancel() => _channel.invokeMethod('cancel');
}
