import 'package:material_ui/material_ui.dart';

import 'tomato_history.dart';

class RecipePage extends StatefulWidget {
  const RecipePage({super.key, required this.uid});

  final String uid;

  @override
  State<RecipePage> createState() => _RecipePageState();
}

class _RecipePageState extends State<RecipePage> {
  late Future<List<TomatoRecipe>?> recipes = TomatoRecipe.read(widget.uid);

  Future<void> refresh() async {
    final next = TomatoRecipe.read(widget.uid);
    setState(() => recipes = next);
    await next.then<void>((_) {}, onError: (Object _) {});
  }

  @override
  Widget build(BuildContext context) {
    return FutureBuilder<List<TomatoRecipe>?>(
      future: recipes,
      builder: (context, snapshot) => RefreshIndicator(
        onRefresh: refresh,
        child: ListView(
          physics: const AlwaysScrollableScrollPhysics(),
          padding: const EdgeInsets.all(16),
          children: [
            if (snapshot.hasError)
              HistoryNotice(
                message: tomatoReadError(snapshot.error, 'recipes'),
                retry: refresh,
              )
            else if (snapshot.hasData)
              if (snapshot.data!.isEmpty)
                const HistoryNotice(
                  message: 'No recipes are saved on your Sauce Mode.',
                )
              else
                for (final recipe in snapshot.data!) _RecipeCard(recipe: recipe)
            else if (snapshot.connectionState == ConnectionState.done)
              const HistoryNotice(
                message: 'Waiting for your Sauce Mode to sync its recipes.',
              )
            else
              const Center(
                child: CircularProgressIndicator(
                  semanticsLabel: 'Loading recipes',
                ),
              ),
          ],
        ),
      ),
    );
  }
}

class _RecipeCard extends StatelessWidget {
  const _RecipeCard({required this.recipe});

  final TomatoRecipe recipe;

  @override
  Widget build(BuildContext context) {
    final tomato = tomatoDuration(recipe.tomato);
    final shortBreak = tomatoDuration(recipe.shortBreak);
    final longBreak = tomatoDuration(recipe.longBreak);
    final perCycle = recipe.allGold;
    final tomatoes = perCycle == 1 ? 'tomato' : 'tomatoes';
    return Card(
      margin: const EdgeInsets.only(bottom: 12),
      child: Padding(
        padding: const EdgeInsets.all(16),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(recipe.name, style: Theme.of(context).textTheme.titleLarge),
            const SizedBox(height: 8),
            Text('$tomato per tomato'),
            Text('$shortBreak short break · $longBreak long break'),
            Text('$perCycle $tomatoes per All Gold'),
          ],
        ),
      ),
    );
  }
}

class HistoryNotice extends StatelessWidget {
  const HistoryNotice({super.key, required this.message, this.retry});

  final String message;
  final VoidCallback? retry;

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 24),
    child: Column(
      children: [
        Text(message, textAlign: TextAlign.center),
        if (retry != null)
          TextButton(onPressed: retry, child: const Text('Retry')),
      ],
    ),
  );
}
