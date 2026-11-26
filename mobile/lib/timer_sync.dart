import 'dart:async';

import 'package:cloud_firestore/cloud_firestore.dart';
import 'package:firebase_auth/firebase_auth.dart';
import 'package:firebase_core/firebase_core.dart';
import 'package:firebase_messaging/firebase_messaging.dart';
import 'package:flutter/widgets.dart';

import 'firebase_options.dart';
import 'timer_blocking.dart';

DocumentReference<Map<String, dynamic>> _timerDocument(String uid) =>
    FirebaseFirestore.instance.doc('users/$uid/timer/current');

Future<void> reconcileTimerFromCloud([TimerBlockingController? controller]) async {
  final user = FirebaseAuth.instance.currentUser;
  if (user == null) return;
  final snapshot = await _timerDocument(user.uid).get();
  await (controller ?? TimerBlockingController(scheduleForegroundDeadline: false)).apply(
    TomatoTimerState.fromFirestore(snapshot.data()),
  );
}

@pragma('vm:entry-point')
Future<void> tomatoMessagingBackgroundHandler(RemoteMessage message) async {
  if (message.data['type'] != 'timer-state-changed') return;
  if (Firebase.apps.isEmpty) {
    await Firebase.initializeApp(options: DefaultFirebaseOptions.currentPlatform);
  }
  await reconcileTimerFromCloud();
}

Future<void> _saveToken(String uid, String? token) async {
  if (token == null || token.isEmpty || token.contains('/')) return;
  await FirebaseFirestore.instance.doc('users/$uid/fcmTokens/$token').set({
    'token': token,
    'platform': 'android',
    'updatedAt': FieldValue.serverTimestamp(),
  });
}

class TimerSyncHost extends StatefulWidget {
  const TimerSyncHost({super.key, required this.uid, required this.child});

  final String uid;
  final Widget child;

  @override
  State<TimerSyncHost> createState() => _TimerSyncHostState();
}

class _TimerSyncHostState extends State<TimerSyncHost>
    with WidgetsBindingObserver {
  final blocker = TimerBlockingController();
  StreamSubscription<DocumentSnapshot<Map<String, dynamic>>>? timerStates;
  StreamSubscription<RemoteMessage>? messages;
  StreamSubscription<String>? tokens;

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    timerStates = _timerDocument(widget.uid).snapshots().listen(
      (snapshot) {
        blocker.apply(TomatoTimerState.fromFirestore(snapshot.data())).ignore();
      },
    );
    messages = FirebaseMessaging.onMessage.listen((message) {
      if (message.data['type'] == 'timer-state-changed') {
        reconcileTimerFromCloud(blocker).ignore();
      }
    });
    tokens = FirebaseMessaging.instance.onTokenRefresh.listen(
      (token) => _saveToken(widget.uid, token).ignore(),
    );
    FirebaseMessaging.instance.getToken().then(
      (token) => _saveToken(widget.uid, token),
    ).ignore();
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.resumed) {
      reconcileTimerFromCloud(blocker).ignore();
    }
  }

  @override
  void dispose() {
    WidgetsBinding.instance.removeObserver(this);
    timerStates?.cancel();
    messages?.cancel();
    tokens?.cancel();
    blocker.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => widget.child;
}
