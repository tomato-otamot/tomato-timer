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

void _logSyncError(String operation, Object error) {
  final code = error is FirebaseException ? error.code : error.runtimeType;
  debugPrint('Sauce Mode timer sync: $operation failed ($code)');
}

Future<void> _reconcileTimerFromCloud({
  TimerBlockingController? controller,
  bool Function()? isActive,
}) async {
  final user = FirebaseAuth.instance.currentUser;
  if (user == null) return;
  try {
    final snapshot = await _timerDocument(user.uid).get();
    if (FirebaseAuth.instance.currentUser?.uid != user.uid ||
        isActive?.call() == false) {
      return;
    }
    final target =
        controller ??
        TimerBlockingController(scheduleForegroundDeadline: false);
    await target.apply(TomatoTimerState.fromFirestore(snapshot.data()));
  } catch (error) {
    _logSyncError('read timer', error);
  }
}

@pragma('vm:entry-point')
Future<void> tomatoMessagingBackgroundHandler(RemoteMessage message) async {
  if (message.data['type'] != 'timer-state-changed') return;
  if (Firebase.apps.isEmpty) {
    await Firebase.initializeApp(
      options: DefaultFirebaseOptions.currentPlatform,
    );
  }
  await _reconcileTimerFromCloud();
}

DocumentReference<Map<String, dynamic>> _tokenDocument(
  String uid,
  String token,
) => FirebaseFirestore.instance.doc('users/$uid/fcmTokens/$token');

class TimerSyncHost extends StatefulWidget {
  const TimerSyncHost({
    super.key,
    required this.uid,
    required this.signOut,
    required this.builder,
  });

  final String uid;
  final Future<void> Function() signOut;
  final Widget Function(Future<void> Function() signOut) builder;

  @override
  State<TimerSyncHost> createState() => _TimerSyncHostState();
}

class _TimerSyncHostState extends State<TimerSyncHost>
    with WidgetsBindingObserver {
  final blocker = TimerBlockingController();
  final registeredTokens = <String>{};
  bool signingOut = false;
  StreamSubscription<DocumentSnapshot<Map<String, dynamic>>>? timerStates;
  StreamSubscription<RemoteMessage>? messages;
  StreamSubscription<String>? tokens;

  bool get active =>
      mounted &&
      !signingOut &&
      FirebaseAuth.instance.currentUser?.uid == widget.uid;

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    _observe();
  }

  void _observe() {
    timerStates = _timerDocument(widget.uid).snapshots().listen(
      (snapshot) {
        if (active) {
          blocker
              .apply(TomatoTimerState.fromFirestore(snapshot.data()))
              .ignore();
        }
      },
      onError: (Object error) =>
          _logSyncError('listen for timer changes', error),
    );
    messages = FirebaseMessaging.onMessage.listen((message) {
      if (message.data['type'] == 'timer-state-changed') {
        _reconcile();
      }
    });
    tokens = FirebaseMessaging.instance.onTokenRefresh.listen(
      (token) => _saveToken(token).ignore(),
      onError: (Object error) =>
          _logSyncError('listen for messaging tokens', error),
    );
    FirebaseMessaging.instance.getToken().then(_saveToken).ignore();
  }

  void _reconcile() {
    if (!active) return;
    _reconcileTimerFromCloud(
      controller: blocker,
      isActive: () => active,
    ).ignore();
  }

  Future<void> _saveToken(String? token) async {
    if (!active || token == null || token.isEmpty || token.contains('/')) {
      return;
    }
    registeredTokens.add(token);
    await _tokenDocument(widget.uid, token).set({
      'token': token,
      'platform': 'android',
      'updatedAt': FieldValue.serverTimestamp(),
    });
  }

  void _stopObserving() {
    timerStates?.cancel().ignore();
    messages?.cancel().ignore();
    tokens?.cancel().ignore();
  }

  Future<void> _cleanup(
    String operation,
    Future<void> Function() action,
  ) async {
    try {
      // An offline phone must still be able to sign out.
      await action().timeout(const Duration(seconds: 3));
    } catch (error) {
      _logSyncError(operation, error);
    }
  }

  Future<void> _signOut() async {
    if (!active) return;
    signingOut = true;
    _stopObserving();
    await Future.wait([
      for (final token in registeredTokens)
        _cleanup(
          'remove messaging registration',
          () => _tokenDocument(widget.uid, token).delete(),
        ),
      _cleanup(
        'invalidate messaging token',
        FirebaseMessaging.instance.deleteToken,
      ),
    ]);
    try {
      await widget.signOut();
    } finally {
      await _cleanup(
        'stop blocking',
        () => blocker.apply(const TomatoTimerState.stopped()),
      );
      if (mounted && FirebaseAuth.instance.currentUser?.uid == widget.uid) {
        signingOut = false;
        _observe();
      }
    }
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.resumed) {
      _reconcile();
    }
  }

  @override
  void dispose() {
    WidgetsBinding.instance.removeObserver(this);
    _stopObserving();
    blocker.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => widget.builder(_signOut);
}
