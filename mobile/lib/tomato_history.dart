import 'package:cloud_firestore/cloud_firestore.dart';

const _server = GetOptions(source: Source.server);

DocumentReference<Map<String, dynamic>> _account(String uid) =>
    FirebaseFirestore.instance.collection('users').doc(uid);

class TomatoRecipe {
  const TomatoRecipe(
    this.name,
    this.tomato,
    this.shortBreak,
    this.allGold,
    this.longBreak,
  );

  final String name;
  final int tomato, shortBreak, allGold, longBreak;

  static Future<List<TomatoRecipe>?> read(String uid) async {
    final snapshot = await _account(uid)
        .collection('activitiesConfig')
        .doc('current')
        .get(_server);
    if (!snapshot.exists) return null;
    final entries = snapshot.data()?['activities'];
    if (entries is! List) return [];
    return [
      for (final entry in entries)
        if (entry case {
          'name': final String name,
          'tomato_time': final int tomato,
          'short_break': final int shortBreak,
          'all_gold': final int allGold,
          'long_break': final int longBreak,
        })
          TomatoRecipe(name, tomato, shortBreak, allGold, longBreak),
    ];
  }
}

class TomatoSession {
  const TomatoSession(
    this.recipeName,
    this.startedAt,
    this.seconds,
    this.completed,
  );

  final String recipeName;
  final DateTime startedAt;
  final int seconds;
  final bool completed;
}

class TomatoHistory {
  int seconds = 0;
  int count = 0;
  int completed = 0;
  final recent = <TomatoSession>[];
  final _recipeSeconds = <(Object?, Object?), ({String name, int seconds})>{};

  List<({String name, int seconds})> get recipes =>
      _recipeSeconds.values.toList()
        ..sort((a, b) => b.seconds.compareTo(a.seconds));

  static Future<TomatoHistory> read(String uid, int days) async {
    const pageSize = 200;
    final now = DateTime.now();
    final start = DateTime(now.year, now.month, now.day - days + 1);
    final end = DateTime(now.year, now.month, now.day + 1);
    final query = _account(uid)
        .collection('sessions')
        .where('startedAt', isGreaterThanOrEqualTo: Timestamp.fromDate(start))
        .where('startedAt', isLessThan: Timestamp.fromDate(end))
        .orderBy('startedAt', descending: true)
        .limit(pageSize);

    final history = TomatoHistory();
    var page = await query.get(_server);
    while (true) {
      for (final doc in page.docs) {
        history._add(doc.data());
      }
      if (page.docs.length < pageSize) return history;
      page = await query.startAfterDocument(page.docs.last).get(_server);
    }
  }

  void _add(Map<String, dynamic> data) {
    final started = data['startedAt'];
    final duration = data['actualFocusSeconds'];
    if (started is! Timestamp ||
        duration is! int ||
        duration < 0 ||
        duration > 86400) {
      return;
    }
    final name = data['activityNameAtStart'] is String
        ? data['activityNameAtStart'] as String
        : 'Unknown recipe';
    final key = (data['deviceId'], data['activityId'] ?? name);
    final recipe = _recipeSeconds[key];
    _recipeSeconds[key] = (
      name: recipe?.name ?? name,
      seconds: (recipe?.seconds ?? 0) + duration,
    );
    final finished = data['outcome'] == 'completed';
    seconds += duration;
    count++;
    if (finished) completed++;
    if (recent.length < 20) {
      recent.add(
        TomatoSession(name, started.toDate().toLocal(), duration, finished),
      );
    }
  }
}

String tomatoDuration(int seconds) {
  final hours = seconds ~/ 3600;
  final minutes = seconds ~/ 60 % 60;
  final remainder = seconds % 60;
  return [
    if (hours > 0) '$hours h',
    if (minutes > 0) '$minutes min',
    if (remainder > 0 || seconds == 0) '$remainder s',
  ].join(' ');
}

String tomatoReadError(Object? error, String dataName) {
  if (error is FirebaseException && error.code == 'permission-denied') {
    return 'Could not read $dataName. Check that you are signed in with the paired Google account.';
  }
  return 'Could not load $dataName. Check your connection and try again.';
}
