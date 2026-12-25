#include <Kotonoha/routing/SchoolDaysPlayDataSession.hpp>
#include <Kotonoha/routing/SchoolDaysBackRules.hpp>
#include <Kotonoha/routing/SchoolDaysPersistenceCodec.hpp>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct FakeGameplayStorage { int serial = 0; };

struct Fixture {
    int creates = 0;
    int destroys = 0;
    int live = 0;
    int maxLive = 0;
    int failCreateAt = -1;
};

struct ChoiceSaveFixture {
    std::vector<uint8_t> bytes;
    std::string sceneKey;
    int64_t savedValue = -2;
    int64_t alternateValue = -1;
    std::string secondSceneKey;
    int64_t secondSavedValue = -2;
};

struct AdvanceSaveFixture {
    std::vector<uint8_t> bytes;
    std::string sceneKey;
    std::string nextSceneKey;
};

struct LiveSnapshot {
    std::unordered_map<std::string, int64_t> session;
    std::unordered_map<std::string, int64_t> global;
    std::vector<uint8_t> slog;
    Kotonoha::SchoolDaysCoordinate presented;
    size_t historyEntries = 0u;
    bool hasPresented = false;
};

[[noreturn]] void Fail(const std::string& message) {
    std::cerr << "SCHOOL DAYS PLAYDATA SESSION GATE FAIL: " << message << '\n';
    std::exit(2);
}

void Check(bool value, const char* message) {
    if (!value) Fail(message);
}

std::vector<uint8_t> ReadBytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) Fail("fixture could not be opened: " + path.string());
    const std::streamoff end = file.tellg();
    if (end <= 0) Fail("fixture is empty: " + path.string());
    std::vector<uint8_t> bytes(static_cast<size_t>(end));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()))) {
        Fail("fixture read failed: " + path.string());
    }
    return bytes;
}

Kotonoha::Gameplay* Create(const char*, Kotonoha_Game*, void* userdata) {
    auto* fixture = static_cast<Fixture*>(userdata);
    const int call = fixture->creates;
    if (call == fixture->failCreateAt) {
        ++fixture->creates;
        return nullptr;
    }
    auto* storage = new FakeGameplayStorage{};
    storage->serial = ++fixture->creates;
    ++fixture->live;
    fixture->maxLive = std::max(fixture->maxLive, fixture->live);
    return reinterpret_cast<Kotonoha::Gameplay*>(storage);
}

void Destroy(Kotonoha::Gameplay* gameplay, void* userdata) {
    auto* fixture = static_cast<Fixture*>(userdata);
    delete reinterpret_cast<FakeGameplayStorage*>(gameplay);
    ++fixture->destroys;
    --fixture->live;
}

Kotonoha::SchoolDaysKtrfGameplayBridge::Factory FactoryFor(Fixture* fixture) {
    Kotonoha::SchoolDaysKtrfGameplayBridge::Factory factory;
    factory.create = &Create;
    factory.destroy = &Destroy;
    factory.userdata = fixture;
    return factory;
}

bool CoordinateForSceneKey(const std::string& sceneKey, int* route, int* scene) {
    if (route == nullptr || scene == nullptr) return false;
    for (int r = 0; r < 64; ++r) {
        for (int s = 0; s < 256; ++s) {
            const char* key = Kotonoha::SchoolDaysBackRules::SceneKeyFor(r, s);
            if (key != nullptr && sceneKey == key) {
                *route = r;
                *scene = s;
                return true;
            }
        }
    }
    return false;
}

ChoiceSaveFixture BuildChoiceSave(const char* ktrfPath, const char* orsRoot,
                                  Kotonoha_KtrfError* error) {
    Kotonoha::SchoolDaysKtrfSession source;
    if (!source.Open(ktrfPath, orsRoot, error)) Fail(error->message);

    // Walk the real new-game route from A00 through the first TWO physical
    // choice nodes (A03 and the next choice reached along option 0), recording
    // both into tag4 so this gate proves multi-choice retail movie-mode replay
    // as well as manual-takeover disarming.
    Kotonoha::SchoolDaysKtrfScene currentScene;
    if (!source.ResetNewGame(&currentScene, error)) Fail(error->message);

    auto readFirstTwoChoiceOptions = [&](int64_t* firstOpt, int64_t* altOpt) {
        auto* adapter = source.Adapter();
        uint32_t choiceCount = 0u;
        uint32_t choiceIndex = KOTONOHA_KTRF_NULL_INDEX;
        Kotonoha_KtrfChoiceOption opt0{};
        if (adapter == nullptr ||
            !Kotonoha_KtrfRouterCurrentChoiceCount(&adapter->router,
                                                   &choiceCount, error) ||
            choiceCount == 0u ||
            !Kotonoha_KtrfRouterCurrentChoiceAt(&adapter->router, 0u,
                                                &choiceIndex, error) ||
            !Kotonoha_KtrfGetChoiceOption(adapter->document, choiceIndex, 0u,
                                          &opt0, error) ||
            opt0.value.kind != KOTONOHA_KTRF_SCALAR_INT64) {
            source.Close();
            Fail("authenticated choice option 0 is unavailable");
        }
        *firstOpt = opt0.value.as.int64_value;
        *altOpt = -1;
        Kotonoha_KtrfChoiceOption opt1{};
        if (Kotonoha_KtrfGetChoiceOption(adapter->document, choiceIndex, 1u,
                                         &opt1, error) &&
            opt1.value.kind == KOTONOHA_KTRF_SCALAR_INT64 &&
            opt1.value.as.int64_value != *firstOpt) {
            *altOpt = opt1.value.as.int64_value;
        }
    };

    ChoiceSaveFixture fixture;
    int choicesRecorded = 0;
    for (int guard = 0; guard < 128 && choicesRecorded < 2; ++guard) {
        Kotonoha::SchoolDaysKtrfSession::StepResult step;
        if (!source.Advance("ktrf:next", &step, error)) Fail(error->message);
        if (step.kind == Kotonoha::SchoolDaysKtrfSession::StepKind::Scene) {
            currentScene = step.scene;
            continue;
        }
        if (step.kind ==
            Kotonoha::SchoolDaysKtrfSession::StepKind::BlockedChoice) {
            int64_t picked = -2;
            int64_t alt = -1;
            readFirstTwoChoiceOptions(&picked, &alt);
            int accepted = 0;
            if (!source.CommitChoice(picked, &accepted, error) ||
                accepted == 0) {
                Fail(error->message);
            }
            if (choicesRecorded == 0) {
                Check(currentScene.sceneKey == "00/00-00-A03",
                      "first new-game physical choice drifted from 00/00-00-A03");
                fixture.sceneKey = currentScene.sceneKey;
                fixture.savedValue = picked;
                fixture.alternateValue = alt;
            } else {
                fixture.secondSceneKey = currentScene.sceneKey;
                fixture.secondSavedValue = picked;
            }
            ++choicesRecorded;
            continue;
        }
        Fail("unexpected KTRF step while building multi-choice PlayData fixture");
    }
    Check(choicesRecorded == 2 && !fixture.secondSceneKey.empty() &&
              fixture.secondSceneKey != fixture.sceneKey,
          "multi-choice PlayData fixture did not reach two distinct choice scenes");
    if (!source.Persistence().ReplaceCurrentScriptSnapshot(
            currentScene.sceneKey, UINT32_C(0x3f800000), source.State(),
            error) ||
        !source.Persistence().SerializeSaveLog(&fixture.bytes, error)) {
        Fail(error->message);
    }
    source.Close();
    return fixture;
}

AdvanceSaveFixture BuildAdvanceSave(const char* ktrfPath, const char* orsRoot,
                                    Kotonoha_KtrfError* error) {
    // SaveFile0030.DAT is the authenticated non-terminal control for this gate:
    // ROUTE=0 / SCENE=2 / 00-00-A02, with the frozen oracle's unconditional
    // t2 transition to 00-00-A03. Rebuild only the minimum equivalent SLog from
    // the same route so the test does not depend on an extra proprietary fixture
    // path while still pinning the exact authenticated coordinate.
    constexpr int route = 0;
    constexpr int scene = 2;
    constexpr const char* sceneKey = "00/00-00-A02";
    constexpr const char* nextSceneKey = "00/00-00-A03";

    const char* mapped = Kotonoha::SchoolDaysBackRules::SceneKeyFor(route, scene);
    Check(mapped != nullptr && std::string(mapped) == sceneKey,
          "authenticated advance fixture coordinate drifted");

    Kotonoha::SchoolDaysKtrfSession source;
    if (!source.Open(ktrfPath, orsRoot, error)) Fail(error->message);

    Kotonoha::SchoolDaysKtrfScene resolved;
    if (!source.ResolveSceneKey(sceneKey, &resolved, error) ||
        !source.DebugActivateNode(resolved.nodeIndex, error) ||
        !source.State().WriteCoordinate(route, scene, error)) {
        Fail(error->message);
    }

    source.Persistence().ResetNewGame();
    if (!source.Persistence().ReplaceCurrentScriptSnapshot(
            sceneKey, UINT32_C(0x3f800000), source.State(), error)) {
        Fail(error->message);
    }

    AdvanceSaveFixture fixture;
    fixture.sceneKey = sceneKey;
    fixture.nextSceneKey = nextSceneKey;
    if (!source.Persistence().SerializeSaveLog(&fixture.bytes, error)) {
        Fail(error->message);
    }
    source.Close();
    return fixture;
}

LiveSnapshot CaptureLive(const Kotonoha::SchoolDaysKtrfSession& session,
                         Kotonoha_KtrfError* error) {
    LiveSnapshot snapshot;
    if (!session.State().EnumerateSessionInts(&snapshot.session, error) ||
        !session.State().EnumerateGlobalInts(&snapshot.global, error) ||
        !session.Persistence().SerializeSaveLog(&snapshot.slog, error)) {
        Fail(error->message);
    }
    snapshot.hasPresented = session.History().HasPresented();
    snapshot.presented = session.History().Presented();
    snapshot.historyEntries = session.History().Entries().size();
    return snapshot;
}

bool SameLive(const LiveSnapshot& a, const LiveSnapshot& b) {
    return a.session == b.session && a.global == b.global && a.slog == b.slog &&
           a.hasPresented == b.hasPresented &&
           a.presented == b.presented && a.historyEntries == b.historyEntries;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: SchoolDaysPlayDataSessionTest "
                     "<route.ktnroute> <ors-root>\n";
        return 2;
    }

    int gameStub = 0;
    auto* game = reinterpret_cast<Kotonoha_Game*>(&gameStub);
    Kotonoha_KtrfError error{};
    const AdvanceSaveFixture baselineSave = BuildAdvanceSave(argv[1], argv[2], &error);
    const auto& saveBytes = baselineSave.bytes;

    Kotonoha::SchoolDaysKtrfSession expectedSave;
    Check(expectedSave.Open(argv[1], argv[2], &error), error.message);
    Kotonoha::SchoolDaysKtrfSession::LoadPlan expectedPlan;
    Check(expectedSave.PlanLoadSave(saveBytes, &expectedPlan, &error), error.message);
    const std::string savedCheckpointSceneKey = expectedPlan.scene.sceneKey;
    Kotonoha::SchoolDaysKtrfScene expectedFreshScene;
    Check(expectedSave.ResetNewGame(&expectedFreshScene, &error), error.message);
    Check(expectedFreshScene.sceneKey == "00/00-00-A00",
          "new-game Replay Data entry drifted from A00");
    expectedSave.Close();

    Fixture fixture;
    Kotonoha::SchoolDaysPlayDataSession session;
    Check(session.Start(argv[1], argv[2], saveBytes, nullptr, game,
                        FactoryFor(&fixture), &error),
          error.message);
    Check(session.IsOpen() && session.CurrentGameplay() != nullptr &&
              session.CurrentScene().sceneKey == expectedFreshScene.sceneKey &&
              session.CurrentScene().sceneKey != savedCheckpointSceneKey &&
              !session.CurrentScene().orsPath.empty(),
          "Replay Data promoted the selected SaveFile checkpoint instead of starting A00");
    Check(session.ChoiceReplayLatchArmed(),
          "PlayData one-shot choice latch was not armed after restore");
    Check(fixture.creates == 1 && fixture.live == 1 && fixture.maxLive == 1,
          "PlayData initial private Gameplay ownership drifted");

    int result = -2;
    bool committed = true;
    Check(session.UpdateChoice(false, &result, &committed, &error) &&
              !committed && result == -2 && session.ChoiceReplayLatchArmed(),
          "SetSELECT-before-start consumed the PlayData choice latch");

    session.Close();
    Check(!session.IsOpen() && fixture.live == 0 && fixture.destroys == 1,
          "PlayData close leaked private Gameplay/session ownership");

    {
        // Production SceneView passes the live GlobalFlag snapshot into the
        // private PlayData owner. Exercise that exact non-null path using a
        // synthetic completed global snapshot so this gate stays self-contained.
        Kotonoha::SchoolDaysKtrfSession globalSource;
        Check(globalSource.Open(argv[1], argv[2], &error), error.message);
        std::vector<uint8_t> emptyGlobal;
        std::string codecError;
        Check(Kotonoha::SchoolDaysPersistenceCodec::SerializeFlgH(
                  Kotonoha::SchoolDaysFlgH{}, &emptyGlobal, &codecError),
              codecError.c_str());
        Check(globalSource.LoadGlobalFlag(emptyGlobal, &error), error.message);
        Check(globalSource.Persistence().WriteGlobalInteger(
                  "AllClear", 11, -1, &globalSource.State(), &error) &&
                  globalSource.Persistence().WriteGlobalInteger(
                      "EndClear", 11, -1, &globalSource.State(), &error),
              error.message);
        std::vector<uint8_t> globalFlagBytes;
        Check(globalSource.SerializeGlobalFlag(&globalFlagBytes, &error), error.message);
        globalSource.Close();
        Fixture globalFixture;
        Kotonoha::SchoolDaysPlayDataSession globalSession;
        Check(globalSession.Start(argv[1], argv[2], saveBytes, &globalFlagBytes,
                                  game, FactoryFor(&globalFixture), &error),
              error.message);
        std::unordered_map<std::string, int64_t> privateGlobals;
        Check(globalSession.Session().State().EnumerateGlobalInts(&privateGlobals,
                                                                  &error),
              error.message);
        const auto allClear = privateGlobals.find("AllClear");
        const auto endClear = privateGlobals.find("EndClear");
        Check(allClear != privateGlobals.end() && allClear->second != 0 &&
                  endClear != privateGlobals.end() && endClear->second != 0,
              "completed GlobalFlag snapshot was not loaded into private PlayData state");
        globalSession.Close();
        Check(globalFixture.live == 0 &&
                  globalFixture.creates == globalFixture.destroys,
              "100% GlobalFlag PlayData close leaked private Gameplay ownership");

        // A later private owner that is started without a GlobalFlag must not
        // inherit the prior 100% snapshot through process-global/session state.
        Fixture isolatedFixture;
        Kotonoha::SchoolDaysPlayDataSession isolatedSession;
        Check(isolatedSession.Start(argv[1], argv[2], saveBytes, nullptr, game,
                                    FactoryFor(&isolatedFixture), &error),
              error.message);
        std::unordered_map<std::string, int64_t> isolatedGlobals;
        Check(isolatedSession.Session().State().EnumerateGlobalInts(&isolatedGlobals,
                                                                    &error),
              error.message);
        const auto isolatedAllClear = isolatedGlobals.find("AllClear");
        Check(isolatedAllClear == isolatedGlobals.end() ||
                  isolatedAllClear->second == 0,
              "completed GlobalFlag leaked from closed PlayData into a new private owner");
        isolatedSession.Close();
        Check(isolatedFixture.live == 0 &&
                  isolatedFixture.creates == isolatedFixture.destroys,
              "post-100% isolation PlayData close leaked private Gameplay ownership");
    }

    Fixture failedFactory;
    failedFactory.failCreateAt = 0;
    Kotonoha::SchoolDaysPlayDataSession failed;
    Check(!failed.Start(argv[1], argv[2], saveBytes, nullptr, game,
                        FactoryFor(&failedFactory), &error),
          "PlayData accepted a failing private Gameplay factory");
    Check(!failed.IsOpen() && failedFactory.live == 0 &&
              failedFactory.destroys == 0,
          "failed PlayData start retained private ownership");

    // The prompt object exists from ORS construction, but native PlayData does
    // not read tag4 until SetSELECT is actually reached. Build an isolated save
    // at a real physical choice node so this gate exercises the accepted KTRF
    // choice and the one-shot tag4 latch rather than mirroring a boolean helper.
    const ChoiceSaveFixture choiceSave = BuildChoiceSave(argv[1], argv[2], &error);
    Fixture choiceFixture;
    Kotonoha::SchoolDaysPlayDataSession choiceSession;
    Check(choiceSession.Start(argv[1], argv[2], choiceSave.bytes, nullptr, game,
                              FactoryFor(&choiceFixture), &error),
          error.message);
    Check(choiceSession.CurrentScene().sceneKey == expectedFreshScene.sceneKey,
          "choice Replay Data did not begin from fresh A00");
    for (int guard = 0;
         guard < 8 && choiceSession.CurrentScene().sceneKey != choiceSave.sceneKey;
         ++guard) {
        bool reachedTerminal = false;
        Check(choiceSession.AdvanceAfterSceneEnd(&reachedTerminal, &error) &&
                  !reachedTerminal,
              error.message);
    }
    Check(choiceSession.CurrentScene().sceneKey == choiceSave.sceneKey,
          "fresh Replay Data path did not reach authenticated A03 choice");
    const LiveSnapshot oracleBefore = CaptureLive(choiceSession.Session(), &error);
    Check(choiceSession.ReplaceRecordedChoiceOracle(choiceSave.bytes, &error),
          error.message);
    const LiveSnapshot oracleAfter = CaptureLive(choiceSession.Session(), &error);
    Check(SameLive(oracleBefore, oracleAfter) &&
              choiceSession.CurrentScene().sceneKey == choiceSave.sceneKey &&
              choiceSession.ChoiceReplayLatchArmed(),
          "armed PlayData tag4-oracle replacement mutated the private checkpoint");
    result = -2;
    committed = true;
    Check(choiceSession.UpdateChoice(false, &result, &committed, &error) &&
              !committed && result == -2 &&
              choiceSession.ChoiceReplayLatchArmed(),
          "pre-SetSELECT frame consumed saved tag4");
    // Automatic SetSELECT endTick (manualSelection=false): even when
    // promptResult carries a conflicting AUTO-mode candidate, retail
    // FUN_00431740 checks Replay Data (+0x98) last, overwrites promptResult
    // with tag4, AND keeps +0x98 armed for every subsequent choice.
    const LiveSnapshot beforeRecordedSetSelect =
        CaptureLive(choiceSession.Session(), &error);
    result = static_cast<int>(choiceSave.alternateValue);
    Check(choiceSession.UpdateChoice(true, &result, &committed, &error,
                                     /*manualSelection=*/false) &&
              committed && result == choiceSave.savedValue &&
              choiceSession.ChoiceReplayLatchArmed(),
          "endTick SetSELECT did not replay tag4 over AUTO while keeping +0x98 armed");
    const LiveSnapshot afterRecordedSetSelect =
        CaptureLive(choiceSession.Session(), &error);
    Check(!SameLive(beforeRecordedSetSelect, afterRecordedSetSelect),
          "fresh Replay Data tag4 choice did not apply its routing effects");
    const int replayedChoice = result;
    committed = true;
    Check(choiceSession.UpdateChoice(true, &result, &committed, &error,
                                     /*manualSelection=*/false) &&
              !committed && result == replayedChoice,
          "fresh Replay Data accepted the same saved choice twice");
    const LiveSnapshot afterDuplicateSetSelect =
        CaptureLive(choiceSession.Session(), &error);
    Check(SameLive(afterRecordedSetSelect, afterDuplicateSetSelect),
          "fresh Replay Data applied saved choice effects more than once");

    // Advance all the way to the SECOND recorded physical choice and verify
    // movie-mode replays it automatically from tag4 as well, keeping +0x98
    // armed throughout.
    for (int guard = 0;
         guard < 128 &&
         choiceSession.CurrentScene().sceneKey != choiceSave.secondSceneKey;
         ++guard) {
        bool reachedTerminal = false;
        Check(choiceSession.AdvanceAfterSceneEnd(&reachedTerminal, &error) &&
                  !reachedTerminal,
              error.message);
    }
    Check(choiceSession.CurrentScene().sceneKey == choiceSave.secondSceneKey &&
              choiceSession.ChoiceReplayLatchArmed(),
          "Replay Data did not reach second recorded choice with +0x98 still armed");
    result = -1;
    committed = false;
    Check(choiceSession.UpdateChoice(true, &result, &committed, &error,
                                     /*manualSelection=*/false) &&
              committed && result == choiceSave.secondSavedValue &&
              choiceSession.ChoiceReplayLatchArmed(),
          "second SetSELECT did not auto-replay from tag4 in movie mode");

    // Restart from A00 and verify manual player takeover (manualSelection=true)
    // disarms +0x98 (retail vtable +0x94(0)), commits the manual choice, and
    // leaves later prompts interactive rather than consulting tag4.
    Check(choiceSession.RestartFromRecordedChoiceOracle(choiceSave.bytes, &error),
          error.message);
    Check(choiceSession.CurrentScene().sceneKey == expectedFreshScene.sceneKey &&
              choiceSession.ChoiceReplayLatchArmed(),
          "Replay Data LOAD did not restart A00 with the selected choice oracle");
    for (int guard = 0;
         guard < 8 && choiceSession.CurrentScene().sceneKey != choiceSave.sceneKey;
         ++guard) {
        bool reachedTerminal = false;
        Check(choiceSession.AdvanceAfterSceneEnd(&reachedTerminal, &error) &&
                  !reachedTerminal,
              error.message);
    }
    Check(choiceSession.CurrentScene().sceneKey == choiceSave.sceneKey,
          "restarted Replay Data did not reach A03 for manual takeover test");
    int manualChoice = static_cast<int>(choiceSave.alternateValue);
    committed = false;
    Check(choiceSession.UpdateChoice(true, &manualChoice, &committed, &error,
                                     /*manualSelection=*/true) &&
              committed && manualChoice == choiceSave.alternateValue &&
              !choiceSession.ChoiceReplayLatchArmed(),
          "manual PlayData choice did not commit override and disarm +0x98");
    // Verify RestartFromRecordedChoiceOracle re-arms +0x98 after disarming.
    Check(choiceSession.RestartFromRecordedChoiceOracle(choiceSave.bytes, &error),
          error.message);
    Check(choiceSession.CurrentScene().sceneKey == expectedFreshScene.sceneKey &&
              choiceSession.ChoiceReplayLatchArmed(),
          "post-disarm RestartFromRecordedChoiceOracle did not re-arm +0x98");
    // Verify AdvanceAfterSceneEnd gracefully resolves BlockedChoice from tag4
    // when a choice scene reaches Next without a prior UpdateChoice call.
    for (int guard = 0;
         guard < 8 && choiceSession.CurrentScene().sceneKey != choiceSave.sceneKey;
         ++guard) {
        bool reachedTerminal = false;
        Check(choiceSession.AdvanceAfterSceneEnd(&reachedTerminal, &error) &&
                  !reachedTerminal,
              error.message);
    }
    Check(choiceSession.CurrentScene().sceneKey == choiceSave.sceneKey,
          "BlockedChoice test did not reach A03");
    bool blockedTerminal = true;
    Check(choiceSession.AdvanceAfterSceneEnd(&blockedTerminal, &error) &&
              !blockedTerminal &&
              choiceSession.CurrentScene().sceneKey != choiceSave.sceneKey &&
              choiceSession.ChoiceReplayLatchArmed(),
          "AdvanceAfterSceneEnd failed to auto-resolve BlockedChoice from tag4");

    choiceSession.Close();
    Check(choiceFixture.live == 0 &&
              choiceFixture.destroys == choiceFixture.creates,
          "choice timing fixture leaked private Gameplay");

    // Keep an independent live session populated while PlayData advances and
    // intentionally fails the *second* physical Gameplay creation. PlayData
    // must discard its private owner atomically and leave the live
    // State/History/Persistence image byte-for-byte/entry-for-entry unchanged.
    Kotonoha::SchoolDaysKtrfSession liveSession;
    Check(liveSession.Open(argv[1], argv[2], &error), error.message);
    Kotonoha::SchoolDaysKtrfScene liveScene;
    Check(liveSession.ResetNewGame(&liveScene, &error), error.message);
    Check(liveSession.State().WriteSessionInt("001", 77, &error), error.message);
    int liveRoute = 0;
    int liveSceneIndex = 0;
    Check(liveSession.State().ReadCoordinate(&liveRoute, &liveSceneIndex, &error),
          error.message);
    Kotonoha::SchoolDaysCoordinate liveCoordinate;
    liveCoordinate.route = liveRoute;
    liveCoordinate.scene = liveSceneIndex;
    liveCoordinate.nodeIndex = liveScene.nodeIndex;
    liveCoordinate.sceneKey = liveScene.sceneKey;
    Check(liveSession.History().Rebase(liveCoordinate, liveSession.State(), &error) &&
              liveSession.Persistence().ReplaceCurrentScriptSnapshot(
                  liveScene.sceneKey, UINT32_C(0x3f800000), liveSession.State(),
                  &error),
          error.message);
    const LiveSnapshot liveBefore = CaptureLive(liveSession, &error);

    const AdvanceSaveFixture advanceSave =
        BuildAdvanceSave(argv[1], argv[2], &error);

    // A SaveFile carrying an A02 checkpoint must still be treated only as
    // Replay Data oracle/history input.  Prove the private owner starts at A00
    // and advances along the fresh route instead of resuming A02 -> A03.
    Fixture advanceProbeFixture;
    Kotonoha::SchoolDaysPlayDataSession advanceProbe;
    Check(advanceProbe.Start(argv[1], argv[2], advanceSave.bytes, nullptr, game,
                             FactoryFor(&advanceProbeFixture), &error),
          error.message);
    Check(advanceProbe.CurrentScene().sceneKey == expectedFreshScene.sceneKey &&
              advanceProbe.CurrentScene().sceneKey != advanceSave.sceneKey,
          "advance fixture incorrectly resumed its SaveFile checkpoint");
    bool terminal = true;
    Check(advanceProbe.AdvanceAfterSceneEnd(&terminal, &error) && !terminal &&
              advanceProbe.CurrentScene().sceneKey == "00/00-00-A01" &&
              advanceProbeFixture.creates == 2 &&
              advanceProbeFixture.destroys == 1 && advanceProbeFixture.live == 1,
          "fresh Replay Data owner did not advance A00 -> A01");
    advanceProbe.Close();
    Check(advanceProbeFixture.live == 0 && advanceProbeFixture.destroys == 2,
          "advance fixture probe leaked private Gameplay ownership");

    Fixture failAfterAdvance;
    failAfterAdvance.failCreateAt = 1;
    Kotonoha::SchoolDaysPlayDataSession failedAfterAdvance;
    Check(failedAfterAdvance.Start(argv[1], argv[2], advanceSave.bytes, nullptr, game,
                                   FactoryFor(&failAfterAdvance), &error),
          error.message);
    terminal = true;
    Check(!failedAfterAdvance.AdvanceAfterSceneEnd(&terminal, &error),
          "PlayData accepted factory failure after private Advance");
    Check(!failedAfterAdvance.IsOpen() &&
              failedAfterAdvance.CurrentGameplay() == nullptr &&
              failAfterAdvance.creates == 2 && failAfterAdvance.destroys == 1 &&
              failAfterAdvance.live == 0,
          "post-Advance factory failure left mixed private ownership");
    const LiveSnapshot liveAfter = CaptureLive(liveSession, &error);
    Check(SameLive(liveBefore, liveAfter),
          "private PlayData failure mutated live State/History/Persistence");
    liveSession.Close();

    std::vector<uint8_t> malformed{0x53, 0x4c, 0x6f, 0x67};
    Fixture malformedFixture;
    Kotonoha::SchoolDaysPlayDataSession malformedSession;
    Check(!malformedSession.Start(argv[1], argv[2], malformed, nullptr, game,
                                  FactoryFor(&malformedFixture), &error) &&
              malformedFixture.creates == 0 && malformedFixture.live == 0,
          "malformed PlayData SaveFile reached Gameplay creation");

    std::cout << "SCHOOL DAYS PLAYDATA SESSION GATE PASS\n"
              << "save_oracle_fresh_a00_start=PASS\n"
              << "choice_latch_deferred_until_setselect=PASS\n"
              << "saved_tag4_replayed_across_multiple_choices=PASS\n"
              << "saved_tag4_overrides_auto_at_endtick=PASS\n"
              << "manual_selection_disarms_replay_latch=PASS\n"
              << "blocked_choice_advance_auto_resolved=PASS\n"
              << "saved_tag4_effects_applied_once=PASS\n"
              << "armed_load_tag4_only=PASS\n"
              << "post_latch_load_restarts_a00=PASS\n"
              << "private_gameplay_ownership=PASS\n"
              << "factory_failure_initial_atomic=PASS\n"
              << "factory_failure_after_advance_atomic=PASS\n"
              << "live_state_history_persistence_isolation=PASS\n"
              << "completed_globalflag_isolation=PASS\n"
              << "malformed_save_fail_closed=PASS\n";
    return 0;
}
