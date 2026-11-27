import 'dart:async';

import 'package:firebase_auth/firebase_auth.dart';

import 'registration.dart';

import 'package:esp_prov_core/esp_prov_core.dart';
import 'package:material_ui/material_ui.dart';
import 'package:mobile_scanner/mobile_scanner.dart';

import 'secure_ble.dart';
import 'wifi_setup_form.dart';

class SecureConnectScreen extends StatefulWidget {
  const SecureConnectScreen({super.key, this.expectedDeviceId});

  final String? expectedDeviceId;

  @override
  State<SecureConnectScreen> createState() => _SecureConnectScreenState();
}

enum _Phase { scan, confirm, busy, verified, registering, linked, failed }

class _SecureConnectScreenState extends State<SecureConnectScreen> {
  var phase = _Phase.scan;
  String message = '';
  TomatoQr? qr;
  TomatoBleAttempt? attempt;

  void scan(BarcodeCapture capture) {
    if (phase != _Phase.scan || capture.barcodes.isEmpty) return;
    final parsed = TomatoQr.parse(capture.barcodes.first.rawValue);
    final expected = widget.expectedDeviceId;
    final String? error;
    if (parsed == null) {
      error = 'Not a Sauce Mode setup QR. Scan the ESP32 screen.';
    } else if (expected != null && parsed.id != expected) {
      error = 'Scan the QR on your linked Sauce Mode ($expected).';
    } else {
      error = null;
    }
    setState(() {
      qr = error == null ? parsed : null;
      phase = error == null ? _Phase.confirm : _Phase.failed;
      message = error ?? '';
    });
  }

  Future<void> stop() async {
    final active = attempt;
    attempt = null;
    await active?.close();
  }

  Future<void> register() async {
    if (phase != _Phase.verified || widget.expectedDeviceId != null) return;
    final device = qr!.id,
        link = attempt!,
        user = FirebaseAuth.instance.currentUser;
    if (user == null) return;
    final api = AccountPairing(user);
    bool current() =>
        mounted &&
        phase == _Phase.registering &&
        FirebaseAuth.instance.currentUser?.uid == user.uid;
    setState(() {
      phase = _Phase.registering;
      message = 'Registering Sauce Mode. Waiting for your account link…';
    });
    try {
      await registerTomato(
        begin: () => api.begin(device),
        deliver: link.deliverGrant,
        confirmed: () =>
            api.confirmed(device).timeout(const Duration(seconds: 10)),
        cancel: api.cancel,
        active: current,
      );
      if (current()) {
        setState(() {
          phase = _Phase.linked;
          message = 'Sauce Mode linked to your account.';
        });
      }
    } catch (e) {
      pairingTrace(
        'registration stopped: ${e is FirebaseException ? e.code : e.runtimeType}',
      );
      if (current()) {
        await stop();
        if (current()) {
          setState(() {
            phase = _Phase.failed;
            message = e is RegistrationProblem ? e.message : 'Could not confirm registration. Return home to check the link or scan again.';
          });
        }
      }
    }
  }

  Future<void> connect() async {
    final active = TomatoBleAttempt();
    attempt = active;
    bool current() => mounted && attempt == active;
    setState(() {
      phase = _Phase.busy;
      message = 'Checking Bluetooth…';
    });
    void failed(String reason) {
      if (!current()) return;
      unawaited(stop());
      setState(() {
        phase = _Phase.failed;
        message = reason;
      });
    }

    try {
      await active.connect(
        qr!,
        (s) {
          if (current()) setState(() => message = s);
        },
        () {
          if (phase != _Phase.registering && phase != _Phase.linked) {
            failed(
              'Disconnected. Check Bluetooth and scan the current QR again.',
            );
          }
        },
      );
      if (current()) setState(() => phase = _Phase.verified);
    } catch (e) {
      failed(switch (e) {
        BleProblem() => e.message,
        HandshakeFailed() || CryptoException() =>
          'Verification failed. Scan the current QR on the intended device.',
        _ => 'Connection failed. Check Bluetooth, move closer and scan again.',
      });
    }
  }

  @override
  void dispose() {
    unawaited(stop());
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Scaffold(
    appBar: AppBar(
      title: Text(
        widget.expectedDeviceId == null ? 'Connect to Sauce Mode' : 'Change Wi-Fi',
      ),
    ),
    body: SafeArea(
      child: Padding(
        padding: const EdgeInsets.all(20),
        child: phase == _Phase.scan
            ? Column(
                children: [
                  const Text('Point the camera at the QR on your Sauce Mode.'),
                  Expanded(
                    child: MobileScanner(
                      onDetect: scan,
                      errorBuilder: (_, _) => const Center(
                        child: Text(
                          'Camera unavailable. Allow Camera in Android Settings, then reopen this screen.',
                        ),
                      ),
                    ),
                  ),
                ],
              )
            : ListView(
                children: [
                  if (qr != null)
                    Text(
                      qr!.id,
                      style: Theme.of(context).textTheme.headlineSmall,
                    ),
                  if (phase == _Phase.confirm)
                    FilledButton(
                      onPressed: connect,
                      child: const Text('Connect securely'),
                    ),
                  if (phase == _Phase.busy) const LinearProgressIndicator(),
                  Text(
                    phase == _Phase.verified
                        ? 'Secure connection verified'
                        : message,
                  ),
                  if (phase == _Phase.verified)
                    WifiSetupForm(
                      request: attempt!.wifiRequest,
                      scanNetworks: attempt!.nearbyNetworks,
                      onRegister: widget.expectedDeviceId == null
                          ? register
                          : null,
                      onLost: () {
                        unawaited(stop());
                        setState(() {
                          phase = _Phase.failed;
                          message = 'Wi-Fi status unavailable. Check the Stage 05 firmware, then scan again.';
                        });
                      },
                    ),
                  if (phase == _Phase.verified)
                    FilledButton(
                      onPressed: () => Navigator.pop(context),
                      child: Text(
                        widget.expectedDeviceId == null ? 'Disconnect' : 'Done',
                      ),
                    ),
                  if (phase == _Phase.registering)
                    const LinearProgressIndicator(),
                  if (phase == _Phase.linked)
                    FilledButton(
                      onPressed: () => Navigator.pop(context),
                      child: const Text('Done'),
                    ),
                  if (phase == _Phase.failed)
                    FilledButton(
                      onPressed: () => setState(() {
                        qr = null;
                        phase = _Phase.scan;
                      }),
                      child: const Text('Scan again'),
                    ),
                ],
              ),
      ),
    ),
  );
}
