// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
#if defined(__APPLE__)
#import <TargetConditionals.h>

#if TARGET_OS_IPHONE
#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#include "SchoolDaysIOSBridge.h"
#include "../src/SchoolDaysAssets.hpp"
#include <Kotonoha/Filesystem/StoragePaths.hpp>
#include <Kotonoha/media/MediaDecoder.hpp>
#include <Kotonoha/routing/SchoolDaysEndBackgroundResolver.hpp>
#include <Kotonoha/routing/SchoolDaysTitleProfile.hpp>
#include <SDL3/SDL.h>

#include <cstring>
#include <string>
#include <vector>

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

// Plays retail TitleBGM directly from user-authorized Packs/Ini.GPK + BGM.GPK
// using shared C++ GPK/FFmpeg decoding, mirroring Android SchoolDaysTitleBgmPlayer.
struct LauncherBgmPlayer {
  AVAudioEngine *engine = nil;
  AVAudioPlayerNode *node = nil;
  AVAudioPCMBuffer *buffer = nil;
  std::string loadedRoot;
  bool wantsPlaying = false;
  bool inBackground = false;
  id bgObserver = nil;
  id fgObserver = nil;

  void installLifecycleObservers() {
    if (bgObserver)
      return;
    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    bgObserver = [nc addObserverForName:UIApplicationDidEnterBackgroundNotification
                                 object:nil
                                  queue:[NSOperationQueue mainQueue]
                             usingBlock:^(NSNotification *) {
                               inBackground = true;
                               if (node && node.isPlaying)
                                 [node pause];
                             }];
    fgObserver = [nc addObserverForName:UIApplicationWillEnterForegroundNotification
                                 object:nil
                                  queue:[NSOperationQueue mainQueue]
                             usingBlock:^(NSNotification *) {
                               inBackground = false;
                               if (wantsPlaying && engine && node && buffer) {
                                 NSError *err = nil;
                                 if (!engine.isRunning)
                                   [engine startAndReturnError:&err];
                                 if (!node.isPlaying)
                                   [node play];
                               }
                             }];
  }

  void stopAndRelease() {
    wantsPlaying = false;
    if (node) {
      [node stop];
      node = nil;
    }
    if (engine) {
      [engine stop];
      engine = nil;
    }
    buffer = nil;
    loadedRoot.clear();
  }

  bool loadFromRoot(const std::string &root) {
    if (root.empty())
      return false;
    if (root == loadedRoot && buffer != nil)
      return true;
    stopAndRelease();
    try {
      SchoolDays::Assets assets(Kotonoha::gameDataDirectory(root));
      Kotonoha::SchoolDaysEndBackgroundResolver::Profile profile;
      std::string error;
      if (!Kotonoha::SchoolDaysTitleProfile::Load(
              assets.root().string(), &profile, &error))
        return false;
      std::vector<Uint8> oggBytes;
      try {
        oggBytes = assets.read(assets.resolve(profile.titleBgmStem + "_loop.ogg"));
      } catch (...) {
        oggBytes = assets.read(assets.resolve(profile.titleBgmStem + ".ogg"));
      }
      Kotonoha::AudioClip clip;
      if (!Kotonoha::MediaDecoder::tryDecodeAudio(oggBytes, clip) ||
          clip.data.empty() || clip.spec.format != SDL_AUDIO_F32 ||
          clip.spec.channels <= 0 || clip.spec.freq <= 0)
        return false;

      const AVAudioChannelCount channels =
          static_cast<AVAudioChannelCount>(clip.spec.channels);
      const std::size_t bytesPerFrame =
          static_cast<std::size_t>(channels) * sizeof(float);
      if (bytesPerFrame == 0 || clip.data.size() < bytesPerFrame)
        return false;
      const AVAudioFrameCount frames =
          static_cast<AVAudioFrameCount>(clip.data.size() / bytesPerFrame);
      AVAudioFormat *fmt = [[AVAudioFormat alloc]
          initStandardFormatWithSampleRate:static_cast<double>(clip.spec.freq)
                                  channels:channels];
      if (!fmt)
        return false;
      AVAudioPCMBuffer *pcm =
          [[AVAudioPCMBuffer alloc] initWithPCMFormat:fmt frameCapacity:frames];
      if (!pcm)
        return false;
      pcm.frameLength = frames;
      float *const *channelData = pcm.floatChannelData;
      if (!channelData)
        return false;
      const Uint8 *raw = clip.data.data();
      for (AVAudioFrameCount f = 0; f < frames; ++f) {
        for (AVAudioChannelCount c = 0; c < channels; ++c) {
          float sample = 0.0f;
          const std::size_t offset =
              (static_cast<std::size_t>(f) * channels + c) * sizeof(float);
          std::memcpy(&sample, raw + offset, sizeof(float));
          channelData[c][f] = sample;
        }
      }

      engine = [[AVAudioEngine alloc] init];
      node = [[AVAudioPlayerNode alloc] init];
      [engine attachNode:node];
      [engine connect:node to:engine.mainMixerNode format:fmt];
      node.volume = 0.60f;
      buffer = pcm;
      loadedRoot = root;
      [node scheduleBuffer:buffer
                    atTime:nil
                   options:AVAudioPlayerNodeBufferLoops
         completionHandler:nil];
      return true;
    } catch (...) {
      stopAndRelease();
      return false;
    }
  }

  void update(const std::string &root, bool enabled) {
    installLifecycleObservers();
    wantsPlaying = enabled;
    if (!enabled || root.empty()) {
      if (node && node.isPlaying)
        [node pause];
      if (root.empty())
        stopAndRelease();
      return;
    }
    if (!loadFromRoot(root))
      return;
    if (inBackground)
      return;
    NSError *err = nil;
    if (!engine.isRunning && ![engine startAndReturnError:&err])
      return;
    if (!node.isPlaying)
      [node play];
  }
};

LauncherBgmPlayer &launcherBgm() {
  static LauncherBgmPlayer player;
  return player;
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
    launcherBgm().stopAndRelease();
    Class<SchoolDaysIOSLauncherPresenterProtocol> cls = presenterClass();
    if (cls && [cls respondsToSelector:@selector(dismiss)]) {
      [cls dismiss];
    }
  });
}

void SchoolDaysIOSUpdateLauncherBgm(const char *rootDirectory, int enabled) {
  std::string root = rootDirectory ? rootDirectory : "";
  const bool wantPlay = enabled != 0;
  runOnMain(^{
    configureAudioSessionOnce();
    launcherBgm().update(root, wantPlay);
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
