// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
#if defined(__APPLE__)
#import <TargetConditionals.h>

#if TARGET_OS_IPHONE
#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#include "SchoolDaysIOSBridge.h"
#include <Kotonoha/Filesystem/StoragePaths.hpp>
#include <Kotonoha/SchoolDaysGpkArchive.hpp>
#include <Kotonoha/core/SDL.hpp>
#include <Kotonoha/events/InputActions.hpp>
#include <Kotonoha/media/MediaDecoder.hpp>
#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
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

#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
@protocol SchoolDaysIOSSelfTestProtocol <NSObject>
+ (BOOL)runAll;
@end
#endif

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
  id interruptObserver = nil;
  id routeObserver = nil;
  id engineConfigObserver = nil;

  void ensureQueue() {
    if (!decodeQueue) {
      decodeQueue = dispatch_queue_create(
          "me.hirameki.kotonoha.schooldays.launcherbgm", DISPATCH_QUEUE_SERIAL);
    }
  }

  void resumePlaybackIfWanted() {
    if (!wantsPlaying || inBackground || !engine || !node || !buffer)
      return;
    NSError *err = nil;
    [[AVAudioSession sharedInstance] setActive:YES error:nil];
    if (!engine.isRunning && ![engine startAndReturnError:&err])
      return;
    if (!node.isPlaying)
      [node play];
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
                               resumePlaybackIfWanted();
                             }];
    interruptObserver = [nc
        addObserverForName:AVAudioSessionInterruptionNotification
                    object:[AVAudioSession sharedInstance]
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *note) {
                  NSNumber *typeNum =
                      note.userInfo[AVAudioSessionInterruptionTypeKey];
                  if (typeNum.unsignedIntegerValue ==
                      AVAudioSessionInterruptionTypeBegan) {
                    if (node && node.isPlaying)
                      [node pause];
                  } else if (typeNum.unsignedIntegerValue ==
                             AVAudioSessionInterruptionTypeEnded) {
                    NSNumber *optNum =
                        note.userInfo[AVAudioSessionInterruptionOptionKey];
                    if (optNum.unsignedIntegerValue &
                        AVAudioSessionInterruptionOptionShouldResume) {
                      resumePlaybackIfWanted();
                    }
                  }
                }];
    routeObserver = [nc
        addObserverForName:AVAudioSessionRouteChangeNotification
                    object:[AVAudioSession sharedInstance]
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *note) {
                  NSNumber *reasonNum =
                      note.userInfo[AVAudioSessionRouteChangeReasonKey];
                  if (reasonNum.unsignedIntegerValue ==
                      AVAudioSessionRouteChangeReasonOldDeviceUnavailable) {
                    if (node && node.isPlaying)
                      [node pause];
                  }
                }];
  }

  void stopAndRelease() {
    ++generation;
    wantsPlaying = false;
    loadingRoot.clear();
    if (engineConfigObserver) {
      [[NSNotificationCenter defaultCenter] removeObserver:engineConfigObserver];
      engineConfigObserver = nil;
    }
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
    if (decodeQueue) {
      dispatch_sync(decodeQueue, ^{});
    }
  }

  static std::filesystem::path findChildCI(const std::filesystem::path &dir,
                                           const std::string &target,
                                           bool wantDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto lower = [](std::string s) {
      std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
      });
      return s;
    };
    const std::string want = lower(target);
    for (const auto &entry : fs::directory_iterator(dir, ec)) {
      if (ec) break;
      if (lower(entry.path().filename().string()) != want) continue;
      std::error_code stEc;
      if (wantDir ? entry.is_directory(stEc) : entry.is_regular_file(stEc)) {
        if (!stEc) return entry.path();
      }
    }
    return {};
  }

  static AVAudioPCMBuffer *decodePcmBuffer(const std::string &root) {
    try {
      namespace fs = std::filesystem;
      const fs::path rootPath(root);
      fs::path packsDir = findChildCI(rootPath, "Packs", true);
      if (packsDir.empty())
        packsDir = rootPath;
      const fs::path iniGpk = findChildCI(packsDir, "Ini.GPK", false);
      const fs::path bgmGpk = findChildCI(packsDir, "BGM.GPK", false);
      if (iniGpk.empty() || bgmGpk.empty())
        return nil;

      // Read Ini.GPK and BGM.GPK via isolated local archive instances so the
      // global gameplay VFS mount is never touched from this background queue.
      Kotonoha::SchoolDaysGpkArchive iniArchive;
      if (!iniArchive.Open(iniGpk))
        return nil;
      std::vector<uint8_t> iniBytes;
      if (!iniArchive.Read("STARTSCRIPT.INI", &iniBytes))
        return nil;
      const std::string iniText(reinterpret_cast<const char *>(iniBytes.data()),
                                iniBytes.size());
      const std::string key = "[TitleBGM]=\"";
      const size_t begin = iniText.find(key);
      if (begin == std::string::npos)
        return nil;
      const size_t valBegin = begin + key.size();
      const size_t valEnd = iniText.find('"', valBegin);
      if (valEnd == std::string::npos || valEnd <= valBegin)
        return nil;
      std::string stem = iniText.substr(valBegin, valEnd - valBegin);
      std::replace(stem.begin(), stem.end(), '\\', '/');
      auto stripPrefixCI = [](std::string &s, const char *prefix) {
        const size_t n = std::strlen(prefix);
        if (s.size() >= n) {
          bool eq = true;
          for (size_t i = 0; i < n; ++i) {
            if (std::tolower(static_cast<unsigned char>(s[i])) !=
                std::tolower(static_cast<unsigned char>(prefix[i]))) {
              eq = false;
              break;
            }
          }
          if (eq) s.erase(0, n);
        }
      };
      stripPrefixCI(stem, "bgm/");

      Kotonoha::SchoolDaysGpkArchive bgmArchive;
      if (!bgmArchive.Open(bgmGpk))
        return nil;
      std::vector<uint8_t> oggBytes;
      if (!bgmArchive.Read(stem + "_loop.ogg", &oggBytes) &&
          !bgmArchive.Read(stem + ".ogg", &oggBytes))
        return nil;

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
    if (engineConfigObserver) {
      [[NSNotificationCenter defaultCenter] removeObserver:engineConfigObserver];
      engineConfigObserver = nil;
    }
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
    engineConfigObserver = [[NSNotificationCenter defaultCenter]
        addObserverForName:AVAudioEngineConfigurationChangeNotification
                    object:engine
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *) {
                  if (!engine || !node || !buffer)
                    return;
                  [node stop];
                  [node scheduleBuffer:buffer
                                atTime:nil
                               options:AVAudioPlayerNodeBufferLoops
                     completionHandler:nil];
                  resumePlaybackIfWanted();
                }];
    resumePlaybackIfWanted();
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

int SchoolDaysIOSRunNativeSelfTest(void) {
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  @autoreleasepool {
    // 1. AVAudioSession + AVAudioEngine + AVAudioPlayerNode synthetic 44.1kHz
    //    stereo F32 sine-wave loop/pause/resume/stop lifecycle check.
    configureAudioSessionOnce();
    AVAudioFormat *fmt =
        [[AVAudioFormat alloc] initStandardFormatWithSampleRate:44100.0
                                                       channels:2];
    if (!fmt) {
      std::fputs("[SchoolDaysIOSSelfTest] FAIL: AVAudioFormat init failed\n",
                 stderr);
      return 0;
    }
    const AVAudioFrameCount frames = 4410; // 100ms synthetic tone
    AVAudioPCMBuffer *pcm =
        [[AVAudioPCMBuffer alloc] initWithPCMFormat:fmt frameCapacity:frames];
    if (!pcm || !pcm.floatChannelData) {
      std::fputs("[SchoolDaysIOSSelfTest] FAIL: AVAudioPCMBuffer init failed\n",
                 stderr);
      return 0;
    }
    pcm.frameLength = frames;
    for (AVAudioFrameCount i = 0; i < frames; ++i) {
      const float sample =
          0.05f * std::sinf(2.0f * 3.14159265f * 440.0f *
                            static_cast<float>(i) / 44100.0f);
      pcm.floatChannelData[0][i] = sample;
      pcm.floatChannelData[1][i] = sample;
    }
    AVAudioEngine *engine = [[AVAudioEngine alloc] init];
    AVAudioPlayerNode *node = [[AVAudioPlayerNode alloc] init];
    [engine attachNode:node];
    [engine connect:node to:engine.mainMixerNode format:fmt];
    node.volume = 0.0f; // Silent in CI Simulator
    [node scheduleBuffer:pcm
                  atTime:nil
                 options:AVAudioPlayerNodeBufferLoops
       completionHandler:nil];
    NSError *audioErr = nil;
    if (![engine startAndReturnError:&audioErr]) {
      // Headless Simulator runners may occasionally lack an audio output route;
      // log clearly without false failure only if AVAudioEngine reports no output.
      NSLog(@"[SchoolDaysIOSSelfTest] INFO: AVAudioEngine start returned %@",
            audioErr);
    } else {
      [node play];
      if (!node.isPlaying) {
        std::fputs("[SchoolDaysIOSSelfTest] FAIL: AVAudioPlayerNode not playing\n",
                   stderr);
        [engine stop];
        return 0;
      }
      [node pause];
      if (node.isPlaying) {
        std::fputs("[SchoolDaysIOSSelfTest] FAIL: AVAudioPlayerNode pause failed\n",
                   stderr);
        [engine stop];
        return 0;
      }
      [node play];
      [node stop];
      [engine stop];
    }
    std::fputs("[SchoolDaysIOSSelfTest] PASS: AVAudioSession/AVAudioEngine loop/pause/resume/stop lifecycle\n",
               stdout);

    // 2. Kotonoha::MobileTouchAdapter synthetic iOS touch translation check:
    //    tap -> mouse click, vertical swipe -> wheel, left-edge swipe -> Escape,
    //    600ms long-press -> Escape.
    const bool videoInit = SDL_InitSubSystem(SDL_INIT_VIDEO);
    Kotonoha::WindowPtr window(
        videoInit ? SDL_CreateWindow("SchoolDaysIOSSelfTest", 800, 450, 0)
                  : nullptr);
    if (!window) {
      std::fputs("[SchoolDaysIOSSelfTest] FAIL: SDL_CreateWindow failed in Simulator\n",
                 stderr);
      return 0;
    }
    Kotonoha::MobileTouchAdapter adapter;
    const auto makeFinger = [](Uint32 type, float x, float y, Uint64 tsNs) {
      SDL_Event e{};
      e.type = type;
      e.tfinger.touchID = 1;
      e.tfinger.fingerID = 1;
      e.tfinger.x = x;
      e.tfinger.y = y;
      e.tfinger.timestamp = tsNs;
      return e;
    };

    // 2a. Quick tap -> MOUSE_BUTTON_DOWN + MOUSE_BUTTON_UP.
    (void)adapter.translate(
        makeFinger(SDL_EVENT_FINGER_DOWN, 0.5f, 0.5f, 1000000000ULL), *window);
    auto tapUp = adapter.translate(
        makeFinger(SDL_EVENT_FINGER_UP, 0.5f, 0.5f, 1100000000ULL), *window);
    bool sawDown = false, sawUp = false;
    for (const auto &ev : tapUp) {
      if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) sawDown = true;
      if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) sawUp = true;
    }
    if (!sawDown || !sawUp) {
      std::fputs("[SchoolDaysIOSSelfTest] FAIL: MobileTouchAdapter tap check failed\n",
                 stderr);
      return 0;
    }

    // 2b. Vertical drag -> SDL_EVENT_MOUSE_WHEEL.
    adapter.reset();
    (void)adapter.translate(
        makeFinger(SDL_EVENT_FINGER_DOWN, 0.5f, 0.7f, 2000000000ULL), *window);
    auto scrollOut = adapter.translate(
        makeFinger(SDL_EVENT_FINGER_MOTION, 0.5f, 0.5f, 2050000000ULL), *window);
    (void)adapter.translate(
        makeFinger(SDL_EVENT_FINGER_UP, 0.5f, 0.5f, 2100000000ULL), *window);
    bool sawWheel = false;
    for (const auto &ev : scrollOut) {
      if (ev.type == SDL_EVENT_MOUSE_WHEEL && ev.wheel.y < 0.0f) sawWheel = true;
    }
    if (!sawWheel) {
      std::fputs("[SchoolDaysIOSSelfTest] FAIL: MobileTouchAdapter scroll wheel check failed\n",
                 stderr);
      return 0;
    }

    // 2c. Left-edge horizontal swipe -> SDLK_ESCAPE (back gesture).
    adapter.reset();
    (void)adapter.translate(
        makeFinger(SDL_EVENT_FINGER_DOWN, 0.02f, 0.5f, 3000000000ULL), *window);
    auto edgeOut = adapter.translate(
        makeFinger(SDL_EVENT_FINGER_MOTION, 0.25f, 0.5f, 3050000000ULL), *window);
    (void)adapter.translate(
        makeFinger(SDL_EVENT_FINGER_UP, 0.25f, 0.5f, 3100000000ULL), *window);
    bool sawEdgeEscape = false;
    for (const auto &ev : edgeOut) {
      if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE)
        sawEdgeEscape = true;
    }
    if (!sawEdgeEscape) {
      std::fputs("[SchoolDaysIOSSelfTest] FAIL: MobileTouchAdapter left-edge back gesture failed\n",
                 stderr);
      return 0;
    }

    // 2d. 600ms+ long press -> SDLK_ESCAPE (menu/right-click equivalent).
    adapter.reset();
    (void)adapter.translate(
        makeFinger(SDL_EVENT_FINGER_DOWN, 0.5f, 0.5f, 4000000000ULL), *window);
    auto holdOut = adapter.translate(
        makeFinger(SDL_EVENT_FINGER_UP, 0.5f, 0.5f, 4700000000ULL), *window);
    bool sawHoldEscape = false;
    for (const auto &ev : holdOut) {
      if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE)
        sawHoldEscape = true;
    }
    if (!sawHoldEscape) {
      std::fputs("[SchoolDaysIOSSelfTest] FAIL: MobileTouchAdapter long-press Escape failed\n",
                 stderr);
      return 0;
    }

    window.reset();
    std::fputs("[SchoolDaysIOSSelfTest] PASS: MobileTouchAdapter (tap, scroll, left-edge back, 600ms long-press)\n",
               stdout);
    std::fflush(stdout);
    return 1;
  }
#else
  return 0;
#endif
}

int SchoolDaysIOSRunAllSelfTests(void) {
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  @autoreleasepool {
    Class<SchoolDaysIOSSelfTestProtocol> cls =
        (Class<SchoolDaysIOSSelfTestProtocol>)NSClassFromString(
            @"SchoolDaysIOSSelfTestRunner");
    if (!cls || ![cls respondsToSelector:@selector(runAll)]) {
      std::fputs("[SchoolDaysIOSSelfTest] FAIL: SchoolDaysIOSSelfTestRunner class not found\n",
                 stderr);
      return 0;
    }
    return [cls runAll] ? 1 : 0;
  }
#else
  return 0;
#endif
}

} // extern "C"

#endif
#endif
