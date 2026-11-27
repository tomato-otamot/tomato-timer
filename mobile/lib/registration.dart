import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';

import 'package:firebase_auth/firebase_auth.dart';
import 'package:flutter/foundation.dart' show debugPrint, kDebugMode;
import 'package:http/http.dart' as http;

import 'device_link.dart';

void pairingTrace(String event) {
  if (kDebugMode) debugPrint('Sauce Mode pairing: $event');
}

class RegistrationProblem implements Exception {
  const RegistrationProblem(this.message);
  final String message;
}

class PairingGrant {
  PairingGrant(this.id, this.ticket);
  final String id, ticket;
  Uint8List packet() {
    if (!RegExp(r'^[A-Za-z0-9]{20}$').hasMatch(id) ||
        !RegExp(r'^[A-Za-z0-9_-]{43}$').hasMatch(ticket)) {
      throw const RegistrationProblem('Invalid pairing response. Retry setup.');
    }
    return Uint8List.fromList([
      2,
      ...ascii.encode(id),
      ...ascii.encode(ticket),
    ]);
  }
}

class AccountPairing {
  AccountPairing(this.user);
  final User user;
  Future<Map<String, dynamic>> post(
    String path,
    Map<String, String> body,
  ) async {
    const base =
        'https://us-central1-tomato-69b63.cloudfunctions.net/pairingSessions';
    final token = await user.getIdToken();
    if (token == null) throw const RegistrationProblem('Sign in again.');
    final client = http.Client();
    try {
      final request = http.Request('POST', Uri.parse('$base$path'))
        ..followRedirects = false
        ..headers.addAll({
          'Authorization': 'Bearer $token',
          'Content-Type': 'application/json',
        })
        ..body = jsonEncode(body);
      final response = await http.Response.fromStream(
        await client.send(request).timeout(const Duration(seconds: 15)),
      ).timeout(const Duration(seconds: 10));
      final operation = path == '/'
          ? 'begin'
          : path == '/unlink'
          ? 'unlink'
          : 'cancel';
      pairingTrace('$operation HTTP ${response.statusCode}');
      if (response.statusCode ~/ 100 != 2) {
        if (path == '/unlink') {
          throw RegistrationProblem(switch (response.statusCode) {
            401 => 'Sign in again to unlink this Sauce Mode.',
            409 => 'This account no longer owns that Sauce Mode.',
            _ => 'Could not unlink. Check your connection and pairing service.',
          });
        }
        throw RegistrationProblem(switch (response.statusCode) {
          404 => 'Device not enrolled or pairing service unavailable.',
          401 => 'Sign in again before pairing.',
          409 =>
            'This account or device is already linked. Return home to check.',
          _ => 'Pairing service unavailable. Check your connection and retry.',
        });
      }
      return jsonDecode(response.body) as Map<String, dynamic>;
    } finally {
      client.close();
    }
  }

  Future<PairingGrant> begin(String device) async {
    if (const bool.fromEnvironment('LOCAL_FIRESTORE')) {
      throw const RegistrationProblem(
        'Restart the app without LOCAL_FIRESTORE for physical pairing.',
      );
    }
    final result = await post('/', {'deviceId': device});
    if (result['deviceId'] != device) {
      throw const RegistrationProblem('Unexpected device in pairing response.');
    }
    return PairingGrant(
      result['sessionId'] as String,
      result['ticket'] as String,
    );
  }

  Future<void> cancel(String id) async {
    await post('/$id/cancel', {});
  }

  Future<void> unlink(String device) async {
    if (const bool.fromEnvironment('LOCAL_FIRESTORE')) {
      throw const RegistrationProblem(
        'Restart without LOCAL_FIRESTORE to unlink a real Sauce Mode.',
      );
    }
    final result = await post('/unlink', {'deviceId': device});
    if (result['status'] != 'unlinked' || result['deviceId'] != device) {
      throw const RegistrationProblem('Unlink was not confirmed.');
    }
  }

  Future<bool> confirmed(String id) async {
    final linked = await loadDeviceLink(user.uid);
    if (linked != null && linked != id) {
      pairingTrace('Firestore link points to a different board');
      throw const RegistrationProblem(
        'Your account is linked to a different Sauce Mode. Check Settings.',
      );
    }
    return linked == id;
  }
}

// A BLE acknowledgement only confirms delivery. The server-side account link
// is authoritative, including when the board's HTTPS reply is lost.
Future<void> registerTomato({
  required Future<PairingGrant> Function() begin,
  required Future<bool> Function(Uint8List) deliver,
  required Future<bool> Function() confirmed,
  required Future<void> Function(String) cancel,
  required bool Function() active,
  Duration wait = const Duration(seconds: 45),
}) async {
  pairingTrace('starting account registration');
  final grant = await begin();
  bool success = false;
  try {
    if (!active()) return;
    final packet = grant.packet();
    try {
      pairingTrace('sending ticket over verified BLE');
      if (!await deliver(packet)) {
        pairingTrace('board did not queue ticket');
        throw const RegistrationProblem('Board busy. Check Wi-Fi and retry.');
      }
      pairingTrace('board queued ticket');
    } finally {
      packet.fillRange(0, packet.length, 0);
    }
    final elapsed = Stopwatch()..start();
    var reads = 0;
    while (active()) {
      ++reads;
      if (await confirmed()) {
        pairingTrace('matching Firestore link confirmed after $reads reads');
        success = true;
        return;
      }
      if (reads == 1 || reads % 5 == 0) {
        pairingTrace(
          'Firestore link absent; read=$reads elapsed=${elapsed.elapsed.inSeconds}s',
        );
      }
      if (elapsed.elapsed >= wait) break;
      await Future<void>.delayed(const Duration(seconds: 2));
    }
    pairingTrace(
      'confirmation ended; reads=$reads elapsed=${elapsed.elapsed.inSeconds}s active=${active()}',
    );
    throw const RegistrationProblem(
      'Registration not confirmed. Return home to check the link or retry.',
    );
  } finally {
    if (!success) {
      try {
        pairingTrace('requesting cancellation');
        await cancel(grant.id);
      } catch (_) {
        pairingTrace('cancellation not confirmed');
        /* Already completed, offline, or expired. */
      }
    }
  }
}
