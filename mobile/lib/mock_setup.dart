import 'package:flutter/foundation.dart';
import 'package:material_ui/material_ui.dart';

import 'app_selection.dart';

enum SetupStep {
  add('Add Sauce Mode', 'Start discovery'),
  discover('Discover or scan device', 'Select demo Sauce Mode'),
  connect('Connecting to Sauce Mode', 'Continue'),
  wifi('Wi-Fi configuration', 'Use demo Wi-Fi'),
  register('Completing registration', 'Simulate success'),
  success('Setup successful', 'Done'),
  failed('Setup failed', 'Retry');

  const SetupStep(this.title, this.action);
  final String title;
  final String action;
}

class MockSetup extends StatefulWidget {
  const MockSetup({
    super.key,
    required this.onClose,
    this.appSelectionService,
  });
  final VoidCallback onClose;
  final AppSelectionService? appSelectionService;

  @override
  State<MockSetup> createState() => _MockSetupState();
}

class _MockSetupState extends State<MockSetup> {
  SetupStep step = SetupStep.add;
  String network = 'Demo Home';

  void move(SetupStep? next) {
    if (next == null) {
      widget.onClose();
    } else {
      setState(() => step = next);
    }
  }

  void back() => move(switch (step) {
    SetupStep.add || SetupStep.success => null,
    SetupStep.discover => SetupStep.add,
    SetupStep.connect => SetupStep.discover,
    SetupStep.wifi => SetupStep.connect,
    SetupStep.register || SetupStep.failed => SetupStep.wifi,
  });

  void advance() => move(switch (step) {
    SetupStep.add => SetupStep.discover,
    SetupStep.discover => SetupStep.connect,
    SetupStep.connect => SetupStep.wifi,
    SetupStep.wifi || SetupStep.failed => SetupStep.register,
    SetupStep.register => SetupStep.success,
    SetupStep.success => null,
  });

  @override
  Widget build(BuildContext context) {
    return PopScope(
      canPop: false,
      onPopInvokedWithResult: (didPop, _) {
        if (!didPop) back();
      },
      child: Scaffold(
        appBar: AppBar(
          leading: BackButton(onPressed: back),
          actions: [
            TextButton(onPressed: widget.onClose, child: const Text('Cancel')),
          ],
        ),
        body: ListView(
          padding: const EdgeInsets.all(24),
          children: [
            Text(step.title, style: Theme.of(context).textTheme.headlineMedium),
            const Text('Setup preview • No device will be registered.'),
            const SizedBox(height: 24),
            switch (step) {
              SetupStep.add => const Text(
                'Preview setup with a simulated Sauce Mode.',
              ),
              SetupStep.discover => const Text(
                'Nearby device: Demo Sauce Mode • DEMO-01',
              ),
              SetupStep.connect => const Text(
                'Previewing a connection to DEMO-01.',
              ),
              SetupStep.wifi => DropdownButton<String>(
                value: network,
                items: [
                  for (final ssid in ['Demo Home', 'Demo Studio'])
                    DropdownMenuItem(value: ssid, child: Text(ssid)),
                ],
                onChanged: (ssid) {
                  if (ssid != null) setState(() => network = ssid);
                },
              ),
              SetupStep.register => Text(
                'Previewing registration on $network. Choose an outcome.',
              ),
              SetupStep.success => const Text(
                'Preview complete. Your account link has not changed.',
              ),
              SetupStep.failed => const Text(
                'Simulated registration error. Retry or change the network.',
              ),
            },
            const SizedBox(height: 24),
            if (defaultTargetPlatform == TargetPlatform.android) ...[
              AppSelectionButton(service: widget.appSelectionService),
              const SizedBox(height: 12),
            ],
            FilledButton(onPressed: advance, child: Text(step.action)),
            if (step == SetupStep.register)
              TextButton(
                onPressed: () => move(SetupStep.failed),
                child: const Text('Simulate failure'),
              ),
          ],
        ),
      ),
    );
  }
}
