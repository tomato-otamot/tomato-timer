
import 'package:material_ui/material_ui.dart';
import 'package:firebase_core/firebase_core.dart';
import 'package:firebase_auth/firebase_auth.dart';
import 'package:firebase_messaging/firebase_messaging.dart';
import 'package:flutter/foundation.dart';
import 'package:google_sign_in/google_sign_in.dart';

import 'app_theme.dart';
import 'firebase_options.dart';
import 'device_home.dart';
import 'device_link.dart';
import 'registration.dart';
import 'recipe_page.dart';
import 'statistics_page.dart';
import 'timer_sync.dart';

// Web OAuth client ID from your Firebase configuration.
const googleWebClientId =
    '714596214052-p5mhpbksp6q1u3ducf875mc73kg4asmc.apps.googleusercontent.com';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();

  await Firebase.initializeApp(
    options: DefaultFirebaseOptions.currentPlatform,
  );
  configureDeviceLinkStore();

  if (defaultTargetPlatform == TargetPlatform.android &&
      !const bool.fromEnvironment('LOCAL_FIRESTORE')) {
    FirebaseMessaging.onBackgroundMessage(tomatoMessagingBackgroundHandler);
  }

  await GoogleSignIn.instance.initialize(
    serverClientId: googleWebClientId,
  );

  debugPrint('Sauce Mode: Firebase and Google initialized');

  runApp(const TomatoApp());
}

class TomatoApp extends StatelessWidget {
  const TomatoApp({super.key});

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      title: 'Sauce Mode',
      debugShowCheckedModeBanner: false,
      theme: tomatoTheme,
      home: const AuthGate(),
    );
  }
}

class AuthGate extends StatefulWidget {
  const AuthGate({super.key});

  @override
  State<AuthGate> createState() => _AuthGateState();
}

class _AuthGateState extends State<AuthGate> {
  late final Stream<User?> authStream;

  @override
  void initState() {
    super.initState();
    authStream = FirebaseAuth.instance.authStateChanges();
  }

  @override
  Widget build(BuildContext context) {
    return StreamBuilder<User?>(
      stream: authStream,
      builder: (context, snapshot) {
        if (snapshot.hasError) {
          return Scaffold(
            body: Center(
              child: Text('Auth error: ${snapshot.error}'),
            ),
          );
        }

        if (snapshot.connectionState ==
            ConnectionState.waiting) {
          return const Scaffold(
            body: Center(
              child: CircularProgressIndicator(),
            ),
          );
        }

        final user = snapshot.data;

        if (user != null) {
          return HomeScreen(user: user);
        }

        return const LoginScreen();
      },
    );
  }
}

class LoginScreen extends StatefulWidget {
  const LoginScreen({super.key});

  @override
  State<LoginScreen> createState() => _LoginScreenState();
}

class _LoginScreenState extends State<LoginScreen> {
  final emailController = TextEditingController();
  final passwordController = TextEditingController();

  bool isLoading = false;
  bool showEmail = false;
  bool isRegistering = false;

  String status = 'Ready to sign in';
  String? errorMessage;

  @override
  void dispose() {
    emailController.dispose();
    passwordController.dispose();
    super.dispose();
  }

  void updateStatus(String message) {
    debugPrint('Sauce Mode auth: $message');

    if (mounted) {
      setState(() {
        status = message;
      });
    }
  }

  void reportError(String stage, Object error) {
    final message = 'FAILED AT: $stage\n$error';

    debugPrint('Sauce Mode auth ERROR: $message');

    if (mounted) {
      setState(() {
        errorMessage = message;
        status = 'Authentication failed';
      });
    }
  }

  // GOOGLE SIGN-IN
  Future<void> signInWithGoogle() async {
    if (isLoading) return;

    setState(() {
      isLoading = true;
      errorMessage = null;
    });

    String stage = 'Google account selection';

    try {
      // STEP 1: Google account authentication
      updateStatus('Step 1: Opening Google account picker');

      final googleUser =
          await GoogleSignIn.instance.authenticate();

      debugPrint(
        'Sauce Mode auth: Google account selected: '
        '${googleUser.email}',
      );

      // STEP 2: Get Google ID token
      stage = 'Getting Google ID token';
      updateStatus('Step 2: Getting Google ID token');

      final googleAuth = googleUser.authentication;
      final idToken = googleAuth.idToken;

      if (idToken == null || idToken.isEmpty) {
        throw StateError('Google returned no ID token');
      }

      // Never print the actual token.
      debugPrint('Sauce Mode auth: Google ID token received');

      // STEP 3: Exchange credential with Firebase
      stage = 'Firebase signInWithCredential';

      updateStatus(
        'Step 3: Authenticating with Firebase',
      );

      final credential = GoogleAuthProvider.credential(
        idToken: idToken,
      );

      final result =
          await FirebaseAuth.instance.signInWithCredential(
        credential,
      );

      debugPrint(
        'Sauce Mode auth: Firebase login successful',
      );

      debugPrint(
        'Sauce Mode auth: Firebase UID: ${result.user?.uid}',
      );

      updateStatus('Google Sign-In successful!');
    } catch (error, stackTrace) {
      reportError(stage, error);
      debugPrintStack(stackTrace: stackTrace);
    } finally {
      if (mounted) {
        setState(() {
          isLoading = false;
        });
      }
    }
  }

  // EMAIL/PASSWORD SIGN-IN OR REGISTRATION
  Future<void> signInWithEmail() async {
    if (isLoading) return;

    final email = emailController.text.trim();
    final password = passwordController.text;

    if (email.isEmpty || password.isEmpty) {
      setState(() {
        errorMessage = 'Enter your email and password.';
      });
      return;
    }

    setState(() {
      isLoading = true;
      errorMessage = null;
    });

    try {
      updateStatus(
        isRegistering
            ? 'Creating Firebase account'
            : 'Signing in with email',
      );

      if (isRegistering) {
        await FirebaseAuth.instance
            .createUserWithEmailAndPassword(
          email: email,
          password: password,
        );
      } else {
        await FirebaseAuth.instance
            .signInWithEmailAndPassword(
          email: email,
          password: password,
        );
      }

      updateStatus('Email authentication successful!');
    } catch (error) {
      reportError('Email authentication', error);
    } finally {
      if (mounted) {
        setState(() {
          isLoading = false;
        });
      }
    }
  }

  @override
  Widget build(BuildContext context) {
    final colors = Theme.of(context).colorScheme;
    return Scaffold(
      body: SafeArea(
        child: Center(
          child: SingleChildScrollView(
            padding: const EdgeInsets.all(24),
            child: ConstrainedBox(
              constraints:
                  const BoxConstraints(maxWidth: 400),
              child: Column(
                crossAxisAlignment:
                    CrossAxisAlignment.stretch,
                children: [
                  Center(
                    child: ClipRRect(
                      borderRadius: BorderRadius.circular(24),
                      child: Image.asset(
                        'assets/sauce_mode.png',
                        width: 112,
                        height: 112,
                        excludeFromSemantics: true,
                      ),
                    ),
                  ),
                  const SizedBox(height: 16),
                  Text(
                    'Sauce Mode',
                    textAlign: TextAlign.center,
                    style: Theme.of(context)
                        .textTheme
                        .headlineLarge,
                  ),
                  const SizedBox(height: 8),
                  const Text(
                    'Your focus, your way.',
                    textAlign: TextAlign.center,
                  ),
                  const SizedBox(height: 40),

                  // Primary Google login button
                  FilledButton.icon(
                    onPressed: isLoading
                        ? null
                        : signInWithGoogle,
                    icon: const Icon(Icons.account_circle),
                    label: const Text(
                      'Continue with Google',
                    ),
                  ),

                  const SizedBox(height: 16),
                  const Center(child: Text('or')),
                  const SizedBox(height: 12),

                  // Optional email/password
                  OutlinedButton(
                    onPressed: isLoading
                        ? null
                        : () {
                            setState(() {
                              showEmail = !showEmail;
                              errorMessage = null;
                            });
                          },
                    child: const Text('Continue with email'),
                  ),

                  if (showEmail) ...[
                    const SizedBox(height: 24),
                    TextField(
                      controller: emailController,
                      keyboardType:
                          TextInputType.emailAddress,
                      autocorrect: false,
                      decoration: const InputDecoration(
                        labelText: 'Email',
                        border: OutlineInputBorder(),
                      ),
                    ),
                    const SizedBox(height: 16),
                    TextField(
                      controller: passwordController,
                      obscureText: true,
                      decoration: const InputDecoration(
                        labelText: 'Password',
                        border: OutlineInputBorder(),
                      ),
                    ),
                    const SizedBox(height: 16),
                    FilledButton(
                      onPressed: isLoading
                          ? null
                          : signInWithEmail,
                      child: Text(
                        isRegistering
                            ? 'Create account'
                            : 'Sign in',
                      ),
                    ),
                    TextButton(
                      onPressed: isLoading
                          ? null
                          : () {
                              setState(() {
                                isRegistering =
                                    !isRegistering;
                                errorMessage = null;
                              });
                            },
                      child: Text(
                        isRegistering
                            ? 'Already have an account? Sign in'
                            : 'No account? Register',
                      ),
                    ),
                  ],

                  const SizedBox(height: 24),

                  // Diagnostic information
                  Text(
                    'Authentication status',
                    style: Theme.of(context)
                        .textTheme
                        .titleMedium,
                  ),
                  const SizedBox(height: 8),
                  Text(status),

                  if (isLoading)
                    const Padding(
                      padding: EdgeInsets.all(16),
                      child: Center(
                        child: CircularProgressIndicator(),
                      ),
                    ),

                  if (errorMessage != null)
                    Container(
                      margin: const EdgeInsets.only(top: 16),
                      padding: const EdgeInsets.all(16),
                      decoration: BoxDecoration(
                        color: colors.errorContainer,
                        border: Border.all(color: colors.error),
                        borderRadius: BorderRadius.circular(12),
                      ),
                      child: SelectableText(
                        errorMessage!,
                        style: TextStyle(
                          color: colors.onErrorContainer,
                          fontSize: 13,
                        ),
                      ),
                    ),
                ],
              ),
            ),
          ),
        ),
      ),
    );
  }
}

class HomeScreen extends StatelessWidget {
  final User user;

  const HomeScreen({
    super.key,
    required this.user,
  });

  Future<void> logout() async {
    try {
      await GoogleSignIn.instance.signOut();
    } catch (e) {
      debugPrint('Google sign-out warning: $e');
    }

    await FirebaseAuth.instance.signOut();
  }

  @override
  Widget build(BuildContext context) {
    DeviceHome home(Future<void> Function() signOut) => DeviceHome(
      key: ValueKey(user.uid),
      loadLink: () => loadDeviceLink(user.uid),
      unlink: AccountPairing(user).unlink,
      logout: signOut,
      activitiesPage: RecipePage(uid: user.uid),
      statisticsPage: StatisticsPage(uid: user.uid),
    );
    if (defaultTargetPlatform != TargetPlatform.android ||
        const bool.fromEnvironment('LOCAL_FIRESTORE')) {
      return home(logout);
    }
    return TimerSyncHost(
      key: ValueKey(user.uid),
      uid: user.uid,
      signOut: logout,
      builder: home,
    );
  }
}
