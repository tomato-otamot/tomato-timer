import 'package:app_blocker/app_blocker.dart';
import 'package:material_ui/material_ui.dart';

const _profileId = 'tomato-focus';
const _allAppsIdentifier = '__all__';

enum AppPickerKind { installedApps, systemPicker }

class AppSelection {
  const AppSelection({required this.selectAll, required this.identifiers});

  final bool selectAll;
  final List<String> identifiers;

  int get count => identifiers.length;
}

abstract class AppSelectionService {
  Future<AppPickerKind> preparePicker();
  Future<List<AppInfo>> loadApps();
  Future<AppSelection> loadSelection();
  Future<void> saveAll();
  Future<void> saveApps(List<String> identifiers);
}

class PluginAppSelectionService implements AppSelectionService {
  PluginAppSelectionService({AppBlocker? blocker})
    : blocker = blocker ?? AppBlocker.instance;

  final AppBlocker blocker;

  @override
  Future<AppPickerKind> preparePicker() async {
    final capabilities = await blocker.getCapabilities();
    if (!capabilities.canBlockApps) {
      throw StateError('App blocking is not supported on this device.');
    }

    var permission = await blocker.checkPermission();
    if (permission != BlockerPermissionStatus.granted) {
      permission = await blocker.requestPermission();
    }
    if (permission != BlockerPermissionStatus.granted) {
      throw StateError(
        'App-blocking permission is required before choosing apps.',
      );
    }

    if (capabilities.canShowActivityPicker) {
      return AppPickerKind.systemPicker;
    }
    if (capabilities.canGetInstalledApps) {
      return AppPickerKind.installedApps;
    }
    throw StateError('This device cannot show an app picker.');
  }

  @override
  Future<List<AppInfo>> loadApps() => blocker.getApps();

  @override
  Future<AppSelection> loadSelection() async {
    final profiles = await blocker.getProfiles();
    final matches = profiles.where((profile) => profile.id == _profileId).toList();
    if (matches.isEmpty) {
      return const AppSelection(selectAll: false, identifiers: []);
    }
    final identifiers = matches.last.appIdentifiers;
    return AppSelection(
      selectAll: identifiers.contains(_allAppsIdentifier),
      identifiers: identifiers.where((id) => id != _allAppsIdentifier).toList(),
    );
  }

  @override
  Future<void> saveAll() => _save(const [_allAppsIdentifier]);

  @override
  Future<void> saveApps(List<String> identifiers) => _save(identifiers);

  Future<void> _save(List<String> identifiers) async {
    final profile = BlockProfile(
      id: _profileId,
      name: 'Tomato focus',
      appIdentifiers: identifiers,
    );
    final exists = (await blocker.getProfiles()).any(
      (saved) => saved.id == _profileId,
    );
    if (exists) {
      await blocker.updateProfile(profile);
    } else {
      await blocker.createProfile(profile);
    }
  }
}

class AppSelectionButton extends StatefulWidget {
  const AppSelectionButton({super.key, this.service});

  final AppSelectionService? service;

  @override
  State<AppSelectionButton> createState() => _AppSelectionButtonState();
}

class _AppSelectionButtonState extends State<AppSelectionButton> {
  late final AppSelectionService service =
      widget.service ?? PluginAppSelectionService();
  AppSelection? selection;
  bool busy = false;

  @override
  void initState() {
    super.initState();
    refresh();
  }

  Future<void> refresh() async {
    try {
      final saved = await service.loadSelection();
      if (mounted) setState(() => selection = saved);
    } catch (_) {
      if (mounted) {
        setState(
          () => selection = const AppSelection(
            selectAll: false,
            identifiers: [],
          ),
        );
      }
    }
  }

  Future<void> choose() async {
    if (busy) return;
    setState(() => busy = true);
    try {
      final picker = await service.preparePicker();
      if (!mounted) return;

      if (picker == AppPickerKind.systemPicker) {
        final action = await showModalBottomSheet<_SystemPickerAction>(
          context: context,
          builder: (_) => const _SystemPickerMenu(),
        );
        if (!mounted || action == null) return;
        if (action == _SystemPickerAction.selectAll) {
          await service.saveAll();
        } else {
          final apps = await service.loadApps();
          if (apps.isEmpty) return;
          await service.saveApps([
            for (final app in apps) app.packageName,
          ]);
        }
      } else {
        final apps = await service.loadApps();
        if (!mounted) return;
        final result = await showModalBottomSheet<_PickerResult>(
          context: context,
          isScrollControlled: true,
          builder: (_) => InstalledAppPicker(
            apps: apps,
            initialIdentifiers: selection?.identifiers ?? const [],
          ),
        );
        if (result == null) return;
        if (result.selectAll) {
          await service.saveAll();
        } else {
          await service.saveApps(result.identifiers);
        }
      }
      await refresh();
    } catch (error) {
      if (mounted) {
        ScaffoldMessenger.of(context).showSnackBar(
          SnackBar(
            content: Text(
              error.toString().replaceFirst('Bad state: ', ''),
            ),
          ),
        );
      }
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  String get label {
    final saved = selection;
    if (saved == null) return 'Choose apps to block';
    if (saved.selectAll) return 'Apps to block: All apps';
    if (saved.count == 0) return 'Choose apps to block';
    return 'Apps to block: ${saved.count} selected';
  }

  @override
  Widget build(BuildContext context) => OutlinedButton.icon(
    onPressed: busy ? null : choose,
    icon: busy
        ? const SizedBox.square(
            dimension: 18,
            child: CircularProgressIndicator(strokeWidth: 2),
          )
        : const Icon(Icons.block),
    label: Text(label),
  );
}

enum _SystemPickerAction { selectAll, chooseApps }

class _SystemPickerMenu extends StatelessWidget {
  const _SystemPickerMenu();

  @override
  Widget build(BuildContext context) => SafeArea(
    child: Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        ListTile(
          leading: const Icon(Icons.select_all),
          title: const Text('Select all'),
          onTap: () => Navigator.pop(context, _SystemPickerAction.selectAll),
        ),
        ListTile(
          leading: const Icon(Icons.apps),
          title: const Text('Choose apps'),
          onTap: () => Navigator.pop(context, _SystemPickerAction.chooseApps),
        ),
        const SizedBox(height: 8),
      ],
    ),
  );
}

class _PickerResult {
  const _PickerResult.apps(this.identifiers) : selectAll = false;
  const _PickerResult.all() : identifiers = const [], selectAll = true;

  final List<String> identifiers;
  final bool selectAll;
}

class InstalledAppPicker extends StatefulWidget {
  const InstalledAppPicker({
    super.key,
    required this.apps,
    this.initialIdentifiers = const [],
  });

  final List<AppInfo> apps;
  final List<String> initialIdentifiers;

  @override
  State<InstalledAppPicker> createState() => _InstalledAppPickerState();
}

class _InstalledAppPickerState extends State<InstalledAppPicker> {
  late final selected = widget.initialIdentifiers.toSet();

  @override
  Widget build(BuildContext context) => SafeArea(
    child: FractionallySizedBox(
      heightFactor: 0.85,
      child: Column(
        children: [
          ListTile(
            leading: const Icon(Icons.select_all),
            title: const Text('Select all'),
            onTap: () => Navigator.pop(context, const _PickerResult.all()),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(24, 4, 24, 12),
            child: Row(
              children: [
                Expanded(
                  child: Text(
                    'Choose apps',
                    style: Theme.of(context).textTheme.titleLarge,
                  ),
                ),
                Text('${selected.length} selected'),
              ],
            ),
          ),
          const Divider(height: 1),
          Expanded(
            child: ListView.builder(
              itemCount: widget.apps.length,
              itemBuilder: (context, index) {
                final app = widget.apps[index];
                return CheckboxListTile(
                  value: selected.contains(app.packageName),
                  title: Text(app.appName),
                  subtitle: Text(app.packageName),
                  onChanged: (checked) {
                    setState(() {
                      if (checked ?? false) {
                        selected.add(app.packageName);
                      } else {
                        selected.remove(app.packageName);
                      }
                    });
                  },
                );
              },
            ),
          ),
          Padding(
            padding: const EdgeInsets.all(16),
            child: Row(
              children: [
                Expanded(
                  child: OutlinedButton(
                    onPressed: () => Navigator.pop(context),
                    child: const Text('Cancel'),
                  ),
                ),
                const SizedBox(width: 12),
                Expanded(
                  child: FilledButton(
                    onPressed: selected.isEmpty
                        ? null
                        : () => Navigator.pop(
                            context,
                            _PickerResult.apps(selected.toList()),
                          ),
                    child: const Text('Save selection'),
                  ),
                ),
              ],
            ),
          ),
        ],
      ),
    ),
  );
}
