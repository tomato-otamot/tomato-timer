import 'package:cloud_firestore/cloud_firestore.dart';
import 'package:flutter/foundation.dart';

// Optional USB-forwarded emulator for Pixel testing with the Stage 01 rules.
void configureDeviceLinkStore() {
  if (kDebugMode && const bool.fromEnvironment('LOCAL_FIRESTORE')) {
    FirebaseFirestore.instance.useFirestoreEmulator(
      '127.0.0.1',
      8080,
      automaticHostMapping: false,
    );
  }
}

Future<String?> loadDeviceLink(String uid) async {
  final snapshot = await FirebaseFirestore.instance
      .collection('userDeviceLinks')
      .doc(uid)
      .get(const GetOptions(source: Source.server));
  if (!snapshot.exists) return null;
  final id = snapshot.data()?['deviceId'];
  if (id is! String || id.trim().isEmpty) {
    throw const FormatException('Invalid device link');
  }
  return id;
}
