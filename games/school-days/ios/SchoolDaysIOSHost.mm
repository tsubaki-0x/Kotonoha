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

#include <cstdint>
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
// using shared C++ GPK/FFmpeg decoding on a background queue, mirroring Android
// SchoolDaysTitleBgmPlayer without blocking the SwiftUI main thread.
struct LauncherBgmPlayer {
  AVAudioEngine *engine = nil;
  AVAudioPlayerNode *node = nil;
  AVAudioPCMBuffer *buffer = nil;
  dispatch_queue_t decodeQueue = nil;
  std::string loadedRoot;
  std::string loadingRoot;
  std::uint64_t generation = 0;
  bool wantsPlaying = false;
  bool inBackground = false;
  id bgObserver = nil;
  id fgObserver = nil;

  void ensureQueue() {
    if (!decodeQueue) {
      decodeQueue = dispatch_queue_create(
          "me.hirameki.kotonoha.schooldays.launcherbgm", DISPATCH_QUEUE_SERIAL);
    }
  }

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
    ++generation;
    wantsPlaying = false;
    loadingRoot.clear();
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

  static AVAudioPCMBuffer *decodePcmBuffer(const std::string &root) {
    try {
      SchoolDays::Assets assets{std::filesystem::path(root)};
      Kotonoha::SchoolDaysEndBackgroundResolver::Profile profile;
      std::string error;
      if (!Kotonoha::SchoolDaysTitleProfile::Load(
              assets.root().string(), &profile, &error))
        return nil;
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
        return nil;

      const AVAudioChannelCount channels =
          static_cast<AVAudioChannelCount>(clip.spec.channels);
      const std::size_t bytesPerFrame =
          static_cast<std::size_t>(channels) * sizeof(float);
      if (bytesPerFrame == 0 || clip.data.size() < bytesPerFrame)
        return nil;
      const AVAudioFrameCount frames =
          static_cast<AVAudioFrameCount>(clip.data.size() / bytesPerFrame);
      AVAudioFormat *fmt = [[AVAudioFormat alloc]
          initStandardFormatWithSampleRate:static_cast<double>(clip.spec.freq)
                                  channels:channels];
      if (!fmt)
        return nil;
      AVAudioPCMBuffer *pcm =
          [[AVAudioPCMBuffer alloc] initWithPCMFormat:fmt frameCapacity:frames];
      if (!pcm)
        return nil;
      pcm.frameLength = frames;
      float *const *channelData = pcm.floatChannelData;
      if (!channelData)
        return nil;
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
      return pcm;
    } catch (...) {
      return nil;
    }
  }

  void attachAndPlay(const std::string &root, AVAudioPCMBuffer *pcm) {
    if (node) {
      [node stop];
      node = nil;
    }
    if (engine) {
      [engine stop];
      engine = nil;
    }
    buffer = pcm;
    loadedRoot = root;
    loadingRoot.clear();
    if (!pcm)
      return;
    engine = [[AVAudioEngine alloc] init];
    node = [[AVAudioPlayerNode alloc] init];
    [engine attachNode:node];
    [engine connect:node to:engine.mainMixerNode format:pcm.format];
    node.volume = 0.60f;
    [node scheduleBuffer:buffer
                  atTime:nil
                 options:AVAudioPlayerNodeBufferLoops
       completionHandler:nil];
    if (wantsPlaying && !inBackground) {
      NSError *err = nil;
      if (!engine.isRunning && ![engine startAndReturnError:&err])
        return;
      if (!node.isPlaying)
        [node play];
    }
  }

  void update(const std::string &root, bool enabled) {
    installLifecycleObservers();
    ensureQueue();
    wantsPlaying = enabled;
    if (!enabled || root.empty()) {
      if (node && node.isPlaying)
        [node pause];
      if (root.empty())
        stopAndRelease();
      return;
    }
    if (root == loadedRoot && buffer != nil && engine && node) {
      if (!inBackground) {
        NSError *err = nil;
        if (!engine.isRunning && ![engine startAndReturnError:&err])
          return;
        if (!node.isPlaying)
          [node play];
      }
      return;
    }
    if (root == loadingRoot)
      return;
    const std::uint64_t gen = ++generation;
    loadingRoot = root;
    std::string rootCopy = root;
    dispatch_async(decodeQueue, ^{
      AVAudioPCMBuffer *pcm = decodePcmBuffer(rootCopy);
      dispatch_async(dispatch_get_main_queue(), ^{
        if (generation != gen)
          return;
        attachAndPlay(rootCopy, pcm);
      });
    });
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
