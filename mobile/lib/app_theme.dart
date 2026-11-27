import 'package:material_ui/material_ui.dart';

const _background = Color(0xff141619);
const _panel = Color(0xff1e2227);
const _control = Color(0xff2a3037);
const _controlHover = Color(0xff414a55);
const _muted = Color(0xffc6ccd2);
const _edge = Color(0xff343b43);
const _inputBorder = Color(0xff69737e);
const _tomatoRed = Color(0xffff7163);
const _breakTeal = Color(0xff5ad7c5);

final tomatoTheme = ThemeData(
  colorScheme: const ColorScheme.dark(
    primary: _tomatoRed,
    onPrimary: _background,
    secondary: _breakTeal,
    onSecondary: _background,
    secondaryContainer: _control,
    onSecondaryContainer: _breakTeal,
    surface: _background,
    onSurface: Colors.white,
    onSurfaceVariant: _muted,
    surfaceContainerLow: _panel,
    surfaceContainer: _panel,
    surfaceContainerHigh: _control,
    surfaceContainerHighest: _controlHover,
    outline: _inputBorder,
    outlineVariant: _edge,
    error: _tomatoRed,
    onError: _background,
    errorContainer: _panel,
    onErrorContainer: _tomatoRed,
  ),
  scaffoldBackgroundColor: _background,
  appBarTheme: const AppBarThemeData(
    backgroundColor: _panel,
    foregroundColor: Colors.white,
    surfaceTintColor: Colors.transparent,
  ),
  navigationBarTheme: const NavigationBarThemeData(
    backgroundColor: _panel,
    surfaceTintColor: Colors.transparent,
    indicatorColor: _control,
  ),
  cardTheme: const CardThemeData(
    color: _panel,
    elevation: 0,
    shape: RoundedRectangleBorder(
      side: BorderSide(color: _edge),
      borderRadius: BorderRadius.all(Radius.circular(14)),
    ),
  ),
  filledButtonTheme: FilledButtonThemeData(
    style: FilledButton.styleFrom(
      backgroundColor: _control,
      foregroundColor: Colors.white,
      side: const BorderSide(color: _tomatoRed),
    ),
  ),
  outlinedButtonTheme: OutlinedButtonThemeData(
    style: OutlinedButton.styleFrom(
      backgroundColor: _control,
      foregroundColor: Colors.white,
      side: const BorderSide(color: _breakTeal),
    ),
  ),
  inputDecorationTheme: const InputDecorationThemeData(
    filled: true,
    fillColor: _panel,
  ),
);
