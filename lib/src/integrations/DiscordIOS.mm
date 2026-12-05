// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
// Native iOS Discord Rich Presence backend (Discord Social SDK 15.1+ optional)
// + Keychain OAuth2 refresh-token storage.
//
// Official Discord Social SDK documentation requires OAuth2 + PKCE Account
// Linking on iOS because Apple's sandbox prohibits local cross-app IPC sockets.
// This file compiles cleanly both WITHOUT the proprietary Discord Social SDK
// (public CI builds) and WITH KOTONOHA_IOS_DISCORD_RPC=1 when the user supplies
// the official discord_partner_sdk.xcframework locally.
#if defined(__APPLE__)
#import <TargetConditionals.h>

#if TARGET_OS_IPHONE
#import <Foundation/Foundation.h>
#import <Security/Security.h>

#include <Kotonoha/integrations/RichPresence.hpp>
#include "../../../games/school-days/ios/SchoolDaysIOSBridge.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#if defined(KOTONOHA_IOS_DISCORD_RPC)
#define DISCORDPP_IMPLEMENTATION
#include <discordpp.h>
#endif

namespace {

constexpr std::uint64_t kSchoolDaysDiscordAppId = UINT64_C(1575710571171684434);

NSString *keychainService() {
  NSString *bundleId = NSBundle.mainBundle.bundleIdentifier;
  if (bundleId.length == 0)
    bundleId = @"me.hirameki.kotonoha.schooldays";
  return [bundleId stringByAppendingString:@".discord-rpc"];
}

bool keychainSave(NSString *account, const std::string &secret) {
  if (!account || secret.empty())
    return false;
  NSData *data = [NSData dataWithBytes:secret.data() length:secret.size()];
  NSDictionary *query = @{
    (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
    (__bridge id)kSecAttrService : keychainService(),
    (__bridge id)kSecAttrAccount : account,
  };
  SecItemDelete((__bridge CFDictionaryRef)query);
  NSDictionary *item = @{
    (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
    (__bridge id)kSecAttrService : keychainService(),
    (__bridge id)kSecAttrAccount : account,
    (__bridge id)kSecValueData : data,
    (__bridge id)kSecAttrAccessible :
        (__bridge id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
  };
  return SecItemAdd((__bridge CFDictionaryRef)item, nullptr) == errSecSuccess;
}

std::string keychainLoad(NSString *account) {
  if (!account)
    return {};
  NSDictionary *query = @{
    (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
    (__bridge id)kSecAttrService : keychainService(),
    (__bridge id)kSecAttrAccount : account,
    (__bridge id)kSecReturnData : @YES,
    (__bridge id)kSecMatchLimit : (__bridge id)kSecMatchLimitOne,
  };
  CFTypeRef result = nullptr;
  const OSStatus status =
      SecItemCopyMatching((__bridge CFDictionaryRef)query, &result);
  if (status != errSecSuccess || !result)
    return {};
  NSData *data = CFBridgingRelease(result);
  if (!data || data.length == 0)
    return {};
  return std::string(static_cast<const char *>(data.bytes), data.length);
}

void keychainDelete(NSString *account) {
  if (!account)
    return;
  NSDictionary *query = @{
    (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
    (__bridge id)kSecAttrService : keychainService(),
    (__bridge id)kSecAttrAccount : account,
  };
  SecItemDelete((__bridge CFDictionaryRef)query);
}

NSString *const kRefreshTokenAccount = @"oauth2-refresh-token";

#if defined(KOTONOHA_IOS_DISCORD_RPC)
std::mutex gAuthMutex;
std::string gActiveAccessToken;

class IOSDiscord final : public Kotonoha::Integrations::PresenceTransport {
public:
  IOSDiscord(std::uint64_t id, std::string image, std::string name)
      : id_(id), image_(std::move(image)), name_(std::move(name)) {}

  bool connect() override {
    close();
    std::string refreshToken = keychainLoad(kRefreshTokenAccount);
    std::string accessToken;
    {
      std::lock_guard<std::mutex> lock(gAuthMutex);
      accessToken = gActiveAccessToken;
    }
    if (accessToken.empty() && refreshToken.empty())
      return false;

    client_ = std::make_unique<discordpp::Client>();
    client_->SetApplicationId(id_);
    if (client_->GetApplicationId() != id_) {
      NSLog(@"[KotonohaPresence] Discord iOS SDK application ID mismatch");
      close();
      return false;
    }

    if (accessToken.empty() && !refreshToken.empty()) {
      auto exchangeState = std::make_shared<std::atomic<int>>(0);
      auto exchangedAccess = std::make_shared<std::string>();
      auto exchangedRefresh = std::make_shared<std::string>();
      client_->RefreshToken(
          id_, refreshToken,
          [exchangeState, exchangedAccess, exchangedRefresh](
              discordpp::ClientResult result, std::string newAccess,
              std::string newRefresh, discordpp::AuthorizationTokenType,
              std::int32_t, std::string) {
            if (result.Successful() && !newAccess.empty()) {
              *exchangedAccess = std::move(newAccess);
              *exchangedRefresh = std::move(newRefresh);
              exchangeState->store(1);
            } else {
              exchangeState->store(-1);
            }
          });
      const auto deadline =
          std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
      while (std::chrono::steady_clock::now() < deadline &&
             exchangeState->load() == 0) {
        discordpp::RunCallbacks();
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
      }
      if (exchangeState->load() != 1) {
        close();
        return false;
      }
      accessToken = *exchangedAccess;
      if (!exchangedRefresh->empty())
        (void)keychainSave(kRefreshTokenAccount, *exchangedRefresh);
      {
        std::lock_guard<std::mutex> lock(gAuthMutex);
        gActiveAccessToken = accessToken;
      }
    }

    auto tokenUpdated = std::make_shared<std::atomic<int>>(0);
    client_->UpdateToken(
        discordpp::AuthorizationTokenType::Bearer, accessToken,
        [tokenUpdated](discordpp::ClientResult result) {
          tokenUpdated->store(result.Successful() ? 1 : -1);
        });
    const auto updateDeadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
    while (std::chrono::steady_clock::now() < updateDeadline &&
           tokenUpdated->load() == 0) {
      discordpp::RunCallbacks();
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (tokenUpdated->load() != 1) {
      close();
      return false;
    }

    auto ready = std::make_shared<std::atomic<bool>>(false);
    client_->SetStatusChangedCallback(
        [ready](discordpp::Client::Status status,
                discordpp::Client::Error, std::int32_t) {
          ready->store(status == discordpp::Client::Status::Ready);
        });
    client_->Connect();
    const auto connectDeadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
    while (std::chrono::steady_clock::now() < connectDeadline &&
           !ready->load()) {
      discordpp::RunCallbacks();
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (!ready->load()) {
      close();
      return false;
    }
    connected_ = true;
    return true;
  }

  bool healthy() override {
    if (!client_ || !connected_)
      return false;
    discordpp::RunCallbacks();
    return client_->GetStatus() == discordpp::Client::Status::Ready;
  }

  bool publish(const std::string &details, std::int64_t start) override {
    if (!client_ || !connected_)
      return false;
    discordpp::Activity activity;
    activity.SetType(discordpp::ActivityTypes::Playing);
    if (!name_.empty())
      activity.SetName(name_);
    activity.SetStatusDisplayType(discordpp::StatusDisplayTypes::Name);
    activity.SetDetails(details);
    discordpp::ActivityTimestamps timestamps;
    timestamps.SetStart(static_cast<std::uint64_t>(start) * 1000u);
    activity.SetTimestamps(timestamps);
    if (!image_.empty()) {
      discordpp::ActivityAssets assets;
      assets.SetLargeImage(image_);
      activity.SetAssets(assets);
    }
    auto result = std::make_shared<std::atomic<int>>(0);
    client_->UpdateRichPresence(
        std::move(activity), [result](discordpp::ClientResult value) {
          result->store(value.Successful() ? 1 : -1);
        });
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    while (std::chrono::steady_clock::now() < deadline) {
      discordpp::RunCallbacks();
      if (result->load() != 0)
        return result->load() == 1;
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    return false;
  }

  void clear() override {
    if (client_) {
      client_->ClearRichPresence();
      discordpp::RunCallbacks();
    }
  }

  void close() noexcept override {
    connected_ = false;
    try {
      if (client_) {
        client_->ClearRichPresence();
        client_->Disconnect();
        discordpp::RunCallbacks();
        client_.reset();
      }
    } catch (...) {
      client_.reset();
    }
  }

private:
  std::uint64_t id_;
  std::string image_;
  std::string name_;
  bool connected_ = false;
  std::unique_ptr<discordpp::Client> client_;
};
#endif

} // namespace

#if defined(KOTONOHA_IOS_DISCORD_RPC)
namespace Kotonoha::Integrations {
bool iosPresenceAvailable() noexcept {
  if (!keychainLoad(kRefreshTokenAccount).empty())
    return true;
  std::lock_guard<std::mutex> lock(gAuthMutex);
  return !gActiveAccessToken.empty();
}

std::unique_ptr<PresenceTransport> discordIOS(std::string id, std::string image,
                                              std::string name) {
  try {
    return std::make_unique<IOSDiscord>(std::stoull(id), std::move(image),
                                        std::move(name));
  } catch (...) {
    return {};
  }
}
} // namespace Kotonoha::Integrations
#endif

extern "C" {

int SchoolDaysIOSDiscordSdkCompiled(void) {
#if defined(KOTONOHA_IOS_DISCORD_RPC)
  return 1;
#else
  return 0;
#endif
}

int SchoolDaysIOSDiscordIsLinked(void) {
  if (!keychainLoad(kRefreshTokenAccount).empty())
    return 1;
#if defined(KOTONOHA_IOS_DISCORD_RPC)
  std::lock_guard<std::mutex> lock(gAuthMutex);
  return gActiveAccessToken.empty() ? 0 : 1;
#else
  return 0;
#endif
}

void SchoolDaysIOSDiscordLinkAccount(SchoolDaysIOSDiscordAuthCallback onComplete,
                                     void *userData) {
#if defined(KOTONOHA_IOS_DISCORD_RPC)
  std::thread([onComplete, userData]() {
    auto client = std::make_shared<discordpp::Client>();
    client->SetApplicationId(kSchoolDaysDiscordAppId);
    auto verifier = client->CreateAuthorizationCodeVerifier();
    discordpp::AuthorizationArgs args;
    args.SetClientId(kSchoolDaysDiscordAppId);
    // Rich Presence only: openid + sdk.social_layer_presence (no voice/DMs).
    args.SetScopes(discordpp::Client::GetDefaultPresenceScopes());
    args.SetCodeChallenge(verifier.Challenge());

    auto done = std::make_shared<std::atomic<int>>(0);
    auto errorMsg = std::make_shared<std::string>();
    const std::string verifierSecret = verifier.Verifier();

    client->Authorize(
        args, [client, verifierSecret, done, errorMsg](
                  discordpp::ClientResult authResult, std::string code,
                  std::string redirectUri) {
          if (!authResult.Successful() || code.empty()) {
            *errorMsg = "Discord authorization was cancelled or declined.";
            done->store(-1);
            return;
          }
          client->GetToken(
              kSchoolDaysDiscordAppId, code, verifierSecret, redirectUri,
              [done, errorMsg](discordpp::ClientResult tokenResult,
                               std::string accessToken,
                               std::string refreshToken,
                               discordpp::AuthorizationTokenType, std::int32_t,
                               std::string) {
                if (!tokenResult.Successful() || accessToken.empty()) {
                  *errorMsg = "Failed to exchange Discord OAuth2 token.";
                  done->store(-1);
                  return;
                }
                if (!refreshToken.empty())
                  (void)keychainSave(kRefreshTokenAccount, refreshToken);
                {
                  std::lock_guard<std::mutex> lock(gAuthMutex);
                  gActiveAccessToken = std::move(accessToken);
                }
                done->store(1);
              });
        });

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(120);
    while (std::chrono::steady_clock::now() < deadline && done->load() == 0) {
      discordpp::RunCallbacks();
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    const bool linked = done->load() == 1;
    const std::string msg = linked
                                ? "Discord account linked for Rich Presence."
                                : (errorMsg->empty()
                                       ? "Discord authorization timed out."
                                       : *errorMsg);
    if (onComplete) {
      NSString *nsMsg =
          [NSString stringWithUTF8String:msg.c_str()] ?: @"Discord status updated.";
      dispatch_async(dispatch_get_main_queue(), ^{
        onComplete(linked ? 1 : 0, nsMsg.UTF8String, userData);
      });
    }
  }).detach();
#else
  if (onComplete) {
    dispatch_async(dispatch_get_main_queue(), ^{
      onComplete(0, "Discord Social SDK for iOS is not bundled in this build.",
                 userData);
    });
  }
#endif
}

void SchoolDaysIOSDiscordUnlinkAccount(void) {
  const std::string refreshToken = keychainLoad(kRefreshTokenAccount);
  keychainDelete(kRefreshTokenAccount);
#if defined(KOTONOHA_IOS_DISCORD_RPC)
  std::string accessToken;
  {
    std::lock_guard<std::mutex> lock(gAuthMutex);
    accessToken = std::move(gActiveAccessToken);
    gActiveAccessToken.clear();
  }
  if (!refreshToken.empty() || !accessToken.empty()) {
    std::thread([refreshToken, accessToken]() {
      auto client = std::make_shared<discordpp::Client>();
      client->SetApplicationId(kSchoolDaysDiscordAppId);
      const std::string &token =
          !refreshToken.empty() ? refreshToken : accessToken;
      auto done = std::make_shared<std::atomic<bool>>(false);
      client->RevokeToken(kSchoolDaysDiscordAppId, token,
                          [done](discordpp::ClientResult) { done->store(true); });
      const auto deadline =
          std::chrono::steady_clock::now() + std::chrono::seconds(3);
      while (std::chrono::steady_clock::now() < deadline && !done->load()) {
        discordpp::RunCallbacks();
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
      }
    }).detach();
  }
#else
  (void)refreshToken;
#endif
}

int SchoolDaysIOSDiscordTestKeychain(void) {
  NSString *testAccount = @"selftest-ephemeral-probe";
  const std::string probe = "kotonoha-ios-keychain-probe-v1";
  keychainDelete(testAccount);
  if (!keychainSave(testAccount, probe))
    return 0;
  const std::string loaded = keychainLoad(testAccount);
  keychainDelete(testAccount);
  const std::string afterDelete = keychainLoad(testAccount);
  return (loaded == probe && afterDelete.empty()) ? 1 : 0;
}

} // extern "C"

#endif
#endif
