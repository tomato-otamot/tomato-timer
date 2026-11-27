import 'package:material_ui/material_ui.dart';

import 'recipe_page.dart' show HistoryNotice;
import 'tomato_history.dart';

class StatisticsPage extends StatefulWidget {
  const StatisticsPage({super.key, required this.uid});

  final String uid;

  @override
  State<StatisticsPage> createState() => _StatisticsPageState();
}

class _StatisticsPageState extends State<StatisticsPage> {
  int days = 30;
  late Future<TomatoHistory> history = TomatoHistory.read(widget.uid, days);

  Future<void> refresh() async {
    final next = TomatoHistory.read(widget.uid, days);
    setState(() => history = next);
    await next.then<void>((_) {}, onError: (Object _) {});
  }

  void changeRange(int? value) {
    if (value == null || value == days) return;
    setState(() {
      days = value;
      history = TomatoHistory.read(widget.uid, days);
    });
  }

  @override
  Widget build(BuildContext context) {
    return FutureBuilder<TomatoHistory>(
      key: ValueKey(days),
      future: history,
      builder: (context, snapshot) => RefreshIndicator(
        onRefresh: refresh,
        child: ListView(
          physics: const AlwaysScrollableScrollPhysics(),
          padding: const EdgeInsets.all(16),
          children: [
            Align(
              alignment: Alignment.centerLeft,
              child: DropdownButton<int>(
                value: days,
                onChanged: changeRange,
                items: [
                  for (final count in [7, 30, 90])
                    DropdownMenuItem(
                      value: count,
                      child: Text('Last $count days'),
                    ),
                ],
              ),
            ),
            if (snapshot.hasError)
              HistoryNotice(
                message: tomatoReadError(snapshot.error, 'statistics'),
                retry: refresh,
              )
            else if (snapshot.data case final TomatoHistory data)
              if (data.count == 0)
                const HistoryNotice(
                  message: 'No synced tomatoes in this date range.',
                )
              else
                _StatisticsSummary(history: data)
            else
              const Center(
                child: CircularProgressIndicator(
                  semanticsLabel: 'Loading statistics',
                ),
              ),
          ],
        ),
      ),
    );
  }
}

class _StatisticsSummary extends StatelessWidget {
  const _StatisticsSummary({required this.history});

  final TomatoHistory history;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context).textTheme;
    final labels = MaterialLocalizations.of(context);
    final count = history.count;
    final completed = history.completed;
    final recipes = history.recipes;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Card(
          child: ListTile(
            title: Text(
              tomatoDuration(history.seconds),
              style: theme.headlineSmall,
            ),
            subtitle: Text(
              'Time cooked · $completed of $count tomatoes completed',
            ),
          ),
        ),
        const SizedBox(height: 20),
        Text('Time by recipe', style: theme.titleLarge),
        for (final recipe in recipes)
          Padding(
            padding: const EdgeInsets.symmetric(vertical: 6),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text('${recipe.name} · ${tomatoDuration(recipe.seconds)}'),
                const SizedBox(height: 4),
                LinearProgressIndicator(
                  value: history.seconds == 0
                      ? 0
                      : recipe.seconds / history.seconds,
                  semanticsLabel: 'Share of cooking time for ${recipe.name}',
                ),
              ],
            ),
          ),
        const SizedBox(height: 20),
        Text('Recent tomatoes', style: theme.titleLarge),
        for (final session in history.recent)
          ListTile(
            contentPadding: EdgeInsets.zero,
            title: Text(session.recipeName),
            subtitle: Text([
              labels.formatMediumDate(session.startedAt),
              tomatoDuration(session.seconds),
              session.completed ? 'Completed' : 'Finished early',
            ].join(' · ')),
          ),
      ],
    );
  }
}
