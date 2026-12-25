#pragma once

#include <string>
#include <map>
#include <vector>

#include <Kotonoha/routing/SchoolDaysKtrfGameplayBridge.hpp>
#include <Kotonoha/routing/SchoolDaysKtrfSession.hpp>

struct Kotonoha_Game;

namespace Kotonoha {

// Isolated implementation of SceneView PlayData.  The selected SaveFile is
// restored as recorded tag4 choice input into a private KTRF session starting
// at A00, while the live narrative owner remains untouched.  Matching retail
// SCHOOLDAYS HQ.exe FUN_00431740, the +0x98 replay latch remains armed across
// automatic tag4 choice replays at SetSELECT endTick and is disarmed only when
// the player manually selects an option before endTick (vtable +0x94(0)).
// Nothing in this object aliases the live SchoolDaysKtrfGameplayBridge.
class SchoolDaysPlayDataSession {
public:
    SchoolDaysPlayDataSession() = default;
    ~SchoolDaysPlayDataSession();

    SchoolDaysPlayDataSession(const SchoolDaysPlayDataSession&) = delete;
    SchoolDaysPlayDataSession& operator=(const SchoolDaysPlayDataSession&) = delete;

    bool Start(const char* ktrfPath, const char* orsRoot,
               const std::vector<uint8_t>& saveBytes,
               const std::vector<uint8_t>* globalFlagBytes,
               Kotonoha_Game* gameContext,
               const SchoolDaysKtrfGameplayBridge::Factory& factory,
               Kotonoha_KtrfError* error);
    void Close();

    bool IsOpen() const { return opened_; }
    Gameplay* CurrentGameplay() const { return currentGameplay_; }
    const SchoolDaysKtrfScene& CurrentScene() const { return currentScene_; }
    bool ChoiceReplayLatchArmed() const { return choiceReplayLatchArmed_; }
    const SchoolDaysKtrfSession& Session() const { return session_; }
    SchoolDaysKtrfSession& Session() { return session_; }

    // While the replay latch is armed, SceneView can replace the tag4 oracle
    // without changing the fresh private playback state.  This is deliberately
    // narrower than a normal LOAD and never touches the live owner.
    bool ReplaceRecordedChoiceOracle(const std::vector<uint8_t>& saveBytes,
                                     Kotonoha_KtrfError* error);

    // Replay Data uses a SaveFile as recorded-choice input, not as a narrative
    // checkpoint.  Selecting another slot after playback has begun therefore
    // restarts the private FILM owner from the new-game entry (A00) while
    // replacing only the tag4 oracle.  The retained normal-game owner is never
    // promoted to the selected SaveFile.
    bool RestartFromRecordedChoiceOracle(const std::vector<uint8_t>& saveBytes,
                                         Kotonoha_KtrfError* error);

    // Commits a resolved prompt into the private router/SLog, matching retail
    // SCHOOLDAYS HQ.exe FUN_00431740:
    // - manualSelection=true (player clicked an option before endTick): when
    //   *promptResult != -2, commits the player's choice and disarms the native
    //   +0x98 replay latch (vtable +0x94(0)) so later prompts stay interactive.
    // - manualSelection=false (SetSELECT reached endTick): while +0x98 is
    //   armed, overwrites *promptResult with recorded tag4 (or -1 when absent),
    //   even over AUTO mode, and keeps +0x98 armed for subsequent choices; once
    //   disarmed, commits *promptResult normally when != -2.
    // promptResult is the Gameplay::promptId storage in production, but keeping
    // this seam scalar makes the routing owner independent from Prompt/SDL UI.
    bool UpdateChoice(bool setSelectReached, int* promptResult, bool* committed,
                      Kotonoha_KtrfError* error, bool manualSelection = false);

    // Called once the current ORS has physically ended.  Routing is advanced
    // only in this private session.  terminal=true destroys the temporary
    // Gameplay and returns ownership to SceneView.
    bool AdvanceAfterSceneEnd(bool* terminal, Kotonoha_KtrfError* error);

private:
    static bool Fail(Kotonoha_KtrfError* error, Kotonoha_KtrfErrorCode code,
                     const char* message);
    bool CreateAndSwap(const SchoolDaysKtrfScene& scene,
                       Kotonoha_KtrfError* error);
    bool PrimeRecordedChoice(int* promptResult, bool* committed,
                             Kotonoha_KtrfError* error);
    bool ParseRecordedChoices(const std::vector<uint8_t>& saveBytes,
                              std::map<std::string, int32_t>* out,
                              Kotonoha_KtrfError* error) const;

    SchoolDaysKtrfSession session_;
    SchoolDaysKtrfGameplayBridge::Factory factory_{};
    Kotonoha_Game* gameContext_ = nullptr;
    Gameplay* currentGameplay_ = nullptr;
    SchoolDaysKtrfScene currentScene_;
    std::map<std::string, int32_t> recordedChoices_;
    bool choiceReplayLatchArmed_ = false;
    bool choiceCommittedForScene_ = false;
    bool opened_ = false;
};

} // namespace Kotonoha
