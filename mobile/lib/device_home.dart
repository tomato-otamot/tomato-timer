import 'package:flutter/foundation.dart';
import 'package:material_ui/material_ui.dart';
import 'package:firebase_core/firebase_core.dart';

import 'mock_setup.dart';
import 'secure_connect_screen.dart';
import 'registration.dart';
import 'app_selection.dart';

class DeviceHome extends StatefulWidget {
  const DeviceHome({
    super.key,
    required this.loadLink,
    required this.logout,
    this.unlink,
    this.appSelectionService,
    this.activitiesPage,
    this.statisticsPage,
  });
  final Future<void> Function(String)? unlink;
  final Future<String?> Function() loadLink;
  final VoidCallback logout;
  final AppSelectionService? appSelectionService;
  final Widget? activitiesPage;
  final Widget? statisticsPage;

  @override
  State<DeviceHome> createState() => _DeviceHomeState();
}

class _DeviceHomeState extends State<DeviceHome> {
  late Future<String?> link = widget.loadLink();
  bool setupOpen = false;
  int tab = 0;
  bool unlinking = false;
  Future<void> unlink(String id) async {
    if (unlinking) return;
    final confirmed = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Unlink this Sauce Mode?'),
        content: Text(
          '$id will be available to pair again. Its saved Wi-Fi settings will stay on the board.',
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, false),
            child: const Text('Cancel'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, true),
            child: const Text('Unlink'),
          ),
        ],
      ),
    );
    if (!mounted || confirmed != true) return;
    setState(() => unlinking = true);
    try {
      await widget.unlink!(id);
      if (mounted) tab = 0;
    } catch (e) {
      if (mounted) {
        ScaffoldMessenger.of(context).showSnackBar(
          SnackBar(
            content: Text(
              e is RegistrationProblem
                  ? e.message
                  : 'Unlink not confirmed. Checking your account link.',
            ),
          ),
        );
      }
    } finally {
      if (mounted) {
        setState(() {
          unlinking = false;
          link = widget.loadLink();
        });
      }
    }
  }

  static const tabs = ['Activities', 'Statistics', 'Settings'];

  @override
  Widget build(BuildContext context) {
    if (setupOpen) {
      return MockSetup(
        onClose: () => setState(() => setupOpen = false),
        appSelectionService: widget.appSelectionService,
      );
    }
    return FutureBuilder<String?>(
      future: link,
      builder: (context, result) {
        Widget content;
        NavigationBar? navigation;
        var title = 'Sauce Mode';
        if (result.connectionState != ConnectionState.done) {
          content = const CircularProgressIndicator(
            semanticsLabel: 'Checking device link',
          );
        } else if (result.hasError) {
          content = Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              const Text('Could not check your device link.'),
              if (result.error case FirebaseException(:final code))
                Text('Firestore: $code')
              else if (result.error is FormatException)
                const Text('The saved link has an invalid device ID.'),
              FilledButton(
                onPressed: () => setState(() {
                  link = widget.loadLink();
                }),
                child: const Text('Retry'),
              ),
            ],
          );
        } else if (result.data == null) {
          content = Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              const Text('Welcome to Sauce Mode'),
              FilledButton(
                onPressed: () async {
                  await Navigator.of(context).push(
                    MaterialPageRoute<void>(
                      builder: (_) => const SecureConnectScreen(),
                    ),
                  );
                  if (mounted) {
                    final refreshed = widget.loadLink();
                    setState(() {
                      link = refreshed;
                    });
                  }
                },
                child: const Text('Set up your Sauce Mode'),
              ),
              if (defaultTargetPlatform == TargetPlatform.android)
                AppSelectionButton(service: widget.appSelectionService),
              TextButton(
                onPressed: () => setState(() => setupOpen = true),
                child: const Text('Preview demo setup'),
              ),
            ],
          );
        } else {
          title = tabs[tab];
          content = switch (tab) {
            0 => widget.activitiesPage ?? const Text('Your activities'),
            1 => widget.statisticsPage ?? const Text('Your statistics'),
            _ => Text('Linked Sauce Mode: ${result.data}'),
          };
          navigation = NavigationBar(
            selectedIndex: tab,
            onDestinationSelected: (index) => setState(() => tab = index),
            destinations: const [
              NavigationDestination(
                icon: Icon(Icons.list),
                label: 'Activities',
              ),
              NavigationDestination(
                icon: Icon(Icons.bar_chart),
                label: 'Statistics',
              ),
              NavigationDestination(
                icon: Icon(Icons.settings),
                label: 'Settings',
              ),
            ],
          );
          if (tab == 2) {
            content = Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                content,
                if (defaultTargetPlatform == TargetPlatform.android)
                  AppSelectionButton(service: widget.appSelectionService),
                TextButton(
                  onPressed: unlinking
                      ? null
                      : () => Navigator.of(context).push<void>(
                          MaterialPageRoute<void>(
                            builder: (_) => SecureConnectScreen(
                              expectedDeviceId: result.data!,
                            ),
                          ),
                        ),
                  child: const Text('Change Wi-Fi'),
                ),
                if (widget.unlink != null)
                  TextButton(
                    onPressed: unlinking ? null : () => unlink(result.data!),
                    child: Text(unlinking ? 'Unlinking…' : 'Unlink Sauce Mode'),
                  ),
              ],
            );
          }
        }
        return Scaffold(
          appBar: AppBar(
            title: Text(title),
            actions: [
              TextButton(
                onPressed: widget.logout,
                child: const Text('Log out'),
              ),
            ],
          ),
          body: Center(child: content),
          bottomNavigationBar: navigation,
        );
      },
    );
  }
}
