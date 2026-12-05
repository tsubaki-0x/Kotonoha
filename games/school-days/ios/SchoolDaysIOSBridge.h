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

void SchoolDaysIOSPresentLauncher(SchoolDaysIOSLaunchCallback onLaunch,
                                  SchoolDaysIOSQuitCallback onQuit,
                                  void *userData);
void SchoolDaysIOSDismissLauncher(void);
void SchoolDaysIOSSetGameplayOrientation(int landscape);
void SchoolDaysIOSPresentError(const char *title, const char *message);
void SchoolDaysIOSUpdateLauncherBgm(const char *rootDirectory, int enabled);

#ifdef __cplusplus
}
#endif

#endif
