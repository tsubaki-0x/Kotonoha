#pragma once

#include <TargetConditionals.h>

#if defined(__APPLE__) && TARGET_OS_IPHONE

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SchoolDaysIOSLaunchRequest {
  const char *directory;
  const char *routePath;
  const char *translationPath;
  const char *gpkLocale;
  const char *subtitleStylePath;
  const char *forcedSubtitlesPath;
  const char *assetOverlayPath;
  int enableLxh;
  int hasAssetOverlay;
} SchoolDaysIOSLaunchRequest;

typedef void (*SchoolDaysIOSLaunchCallback)(
    const SchoolDaysIOSLaunchRequest *request, void *userData);
typedef void (*SchoolDaysIOSQuitCallback)(void *userData);
typedef void (*SchoolDaysIOSDiscordAuthCallback)(int linked,
                                                 const char *message,
                                                 void *userData);

void SchoolDaysIOSPresentLauncher(SchoolDaysIOSLaunchCallback onLaunch,
                                  SchoolDaysIOSQuitCallback onQuit,
                                  void *userData);
void SchoolDaysIOSDismissLauncher(void);
void SchoolDaysIOSSetGameplayOrientation(int landscape);
void SchoolDaysIOSPresentError(const char *title, const char *message);
void SchoolDaysIOSUpdateLauncherBgm(const char *rootDirectory, int enabled);

// Optional Discord Social SDK for iOS bridge (Keychain OAuth2 + PKCE).
int SchoolDaysIOSDiscordSdkCompiled(void);
int SchoolDaysIOSDiscordIsLinked(void);
void SchoolDaysIOSDiscordLinkAccount(SchoolDaysIOSDiscordAuthCallback onComplete,
                                     void *userData);
void SchoolDaysIOSDiscordUnlinkAccount(void);
int SchoolDaysIOSDiscordTestKeychain(void);

// Synthetic Simulator self-test hooks (compiled only in non-DIST builds).
int SchoolDaysIOSRunNativeSelfTest(void);
int SchoolDaysIOSRunAllSelfTests(void);

#ifdef __cplusplus
}
#endif

#endif
