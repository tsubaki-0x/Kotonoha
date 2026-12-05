// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
#if defined(__APPLE__)
#import <TargetConditionals.h>

#if TARGET_OS_IPHONE
#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#include "SchoolDaysIOSBridge.h"
#include <SDL3/SDL.h>

typedef void (^SchoolDaysIOSLaunchBlock)(
    NSString *directory, NSString *routePath, NSString *translationPath,
    NSString *gpkLocale, NSString *subtitleStylePath,
    NSString *forcedSubtitlesPath, NSString *assetOverlayPath, BOOL enableLxh,
    BOOL hasAssetOverlay);

typedef void (^SchoolDaysIOSQuitBlock)(void);

@protocol SchoolDaysIOSLauncherPresenterProtocol <NSObject>
+ (void)presentWithOnLaunch:(SchoolDaysIOSLaunchBlock)onLaunch
                     onQuit:(SchoolDaysIOSQuitBlock)onQuit;
+ (void)dismiss;
@end

namespace {
Class<SchoolDaysIOSLauncherPresenterProtocol> presenterClass() {
  return (Class<SchoolDaysIOSLauncherPresenterProtocol>)NSClassFromString(
      @"SchoolDaysIOSLauncherPresenter");
}

void runOnMain(dispatch_block_t block) {
  if ([NSThread isMainThread]) {
    block();
  } else {
    dispatch_async(dispatch_get_main_queue(), block);
  }
}

void configureAudioSessionOnce() {
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    AVAudioSession *session = [AVAudioSession sharedInstance];
    NSError *error = nil;
    [session setCategory:AVAudioSessionCategoryPlayback
                    mode:AVAudioSessionModeDefault
                 options:AVAudioSessionCategoryOptionMixWithOthers
                   error:&error];
    [session setActive:YES error:nil];
    [[NSNotificationCenter defaultCenter]
        addObserverForName:AVAudioSessionInterruptionNotification
                    object:session
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *note) {
                  NSNumber *typeNum =
                      note.userInfo[AVAudioSessionInterruptionTypeKey];
                  if (typeNum.unsignedIntegerValue ==
                      AVAudioSessionInterruptionTypeEnded) {
                    [[AVAudioSession sharedInstance] setActive:YES error:nil];
                  }
                }];
  });
}
} // namespace

extern "C" {

void SchoolDaysIOSPresentLauncher(SchoolDaysIOSLaunchCallback onLaunch,
                                  SchoolDaysIOSQuitCallback onQuit,
                                  void *userData) {
  configureAudioSessionOnce();
  runOnMain(^{
    Class<SchoolDaysIOSLauncherPresenterProtocol> cls = presenterClass();
    if (!cls || ![cls respondsToSelector:@selector(presentWithOnLaunch:onQuit:)]) {
      NSLog(@"[SchoolDaysIOS] SwiftUI launcher presenter unavailable");
      return;
    }
    [cls
        presentWithOnLaunch:^(
            NSString *directory, NSString *routePath, NSString *translationPath,
            NSString *gpkLocale, NSString *subtitleStylePath,
            NSString *forcedSubtitlesPath, NSString *assetOverlayPath,
            BOOL enableLxh, BOOL hasAssetOverlay) {
          if (!onLaunch)
            return;
          SchoolDaysIOSLaunchRequest req{};
          req.directory = directory.UTF8String ?: "";
          req.routePath = routePath.UTF8String ?: "";
          req.translationPath = translationPath.UTF8String ?: "";
          req.gpkLocale = gpkLocale.UTF8String ?: "";
          req.subtitleStylePath = subtitleStylePath.UTF8String ?: "";
          req.forcedSubtitlesPath = forcedSubtitlesPath.UTF8String ?: "";
          req.assetOverlayPath = assetOverlayPath.UTF8String ?: "";
          req.enableLxh = enableLxh ? 1 : 0;
          req.hasAssetOverlay = hasAssetOverlay ? 1 : 0;
          onLaunch(&req, userData);
        }
                     onQuit:^{
                       if (onQuit)
                         onQuit(userData);
                     }];
  });
}

void SchoolDaysIOSDismissLauncher(void) {
  runOnMain(^{
    Class<SchoolDaysIOSLauncherPresenterProtocol> cls = presenterClass();
    if (cls && [cls respondsToSelector:@selector(dismiss)]) {
      [cls dismiss];
    }
  });
}

void SchoolDaysIOSSetGameplayOrientation(int landscape) {
  SDL_SetHint(SDL_HINT_ORIENTATIONS,
              landscape ? "LandscapeLeft LandscapeRight" : "Portrait");
  runOnMain(^{
    if (@available(iOS 16.0, *)) {
      UIInterfaceOrientationMask mask =
          landscape ? UIInterfaceOrientationMaskLandscape
                    : UIInterfaceOrientationMaskPortrait;
      for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:[UIWindowScene class]])
          continue;
        UIWindowScene *windowScene = (UIWindowScene *)scene;
        UIWindowSceneGeometryPreferencesIOS *prefs =
            [[UIWindowSceneGeometryPreferencesIOS alloc]
                initWithInterfaceOrientations:mask];
        [windowScene requestGeometryUpdateWithPreferences:prefs
                                             errorHandler:^(NSError *error) {
                                               if (error) {
                                                 NSLog(@"[SchoolDaysIOS] "
                                                        "Orientation update "
                                                        "notice: %@",
                                                       error);
                                               }
                                             }];
        for (UIWindow *window in windowScene.windows) {
          [window.rootViewController
              setNeedsUpdateOfSupportedInterfaceOrientations];
        }
      }
    } else {
      [UIViewController attemptRotationToDeviceOrientation];
    }
  });
}

void SchoolDaysIOSPresentError(const char *title, const char *message) {
  NSString *nsTitle = (title && title[0] != '\0')
                          ? [NSString stringWithUTF8String:title]
                          : @"School Days HQ Error";
  NSString *nsMessage = (message && message[0] != '\0')
                            ? [NSString stringWithUTF8String:message]
                            : @"Unknown error";
  runOnMain(^{
    UIWindow *keyWindow = nil;
    for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
      if (![scene isKindOfClass:[UIWindowScene class]])
        continue;
      UIWindowScene *windowScene = (UIWindowScene *)scene;
      for (UIWindow *window in windowScene.windows) {
        if (window.isKeyWindow) {
          keyWindow = window;
          break;
        }
      }
      if (!keyWindow)
        keyWindow = windowScene.windows.firstObject;
      if (keyWindow)
        break;
    }
    UIViewController *top = keyWindow.rootViewController;
    while (top.presentedViewController) {
      top = top.presentedViewController;
    }
    if (!top) {
      NSLog(@"[SchoolDaysIOS] Error (%@): %@", nsTitle, nsMessage);
      return;
    }
    UIAlertController *alert = [UIAlertController
        alertControllerWithTitle:nsTitle
                         message:nsMessage
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                              style:UIAlertActionStyleDefault
                                            handler:nil]];
    [top presentViewController:alert animated:YES completion:nil];
  });
}

} // extern "C"

#endif
#endif
