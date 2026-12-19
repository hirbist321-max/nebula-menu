#include <Geode/Geode.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/CCTransitionFade.hpp>
#include <Geode/modify/FMODAudioEngine.hpp>
#include <Geode/modify/GameObject.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/loader/GameEvent.hpp>
#include <Geode/loader/SettingV3.hpp>

#if __has_include(<Geode/modify/CCParticleSystemQuad.hpp>)
    #include <Geode/modify/CCParticleSystemQuad.hpp>
    #define NEBULA_HAS_PARTICLE_HOOK 1
#else
    #define NEBULA_HAS_PARTICLE_HOOK 0
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <string_view>
#include <vector>

using namespace geode::prelude;

namespace nebula {
    struct MacroEvent {
        std::int64_t frame = 0;
        bool down = false;
        int button = 1;
        bool player1 = true;
    };

    inline bool getBool(char const* key) {
        return Mod::get()->getSettingValue<bool>(key);
    }

    inline void setBool(char const* key, bool value) {
        Mod::get()->setSettingValue<bool>(key, value);
    }

    inline double getNumber(char const* key) {
        return Mod::get()->getSettingValue<double>(key);
    }

    inline void setNumber(char const* key, double value) {
        Mod::get()->setSettingValue<double>(key, value);
    }

    double g_originalFrameInterval = 1.0 / 60.0;
    bool g_recording = false;
    bool g_playingMacro = false;
    bool g_injectingMacro = false;
    std::vector<MacroEvent> g_macro;
    std::array<bool, 9> g_macroPressedP1{};
    std::array<bool, 9> g_macroPressedP2{};
    std::size_t g_macroCursor = 0;
    std::int64_t g_recordStartFrame = 0;
    std::int64_t g_playbackStartFrame = 0;
    std::int64_t g_lastAutoTick = -1;
    std::int64_t g_autoTicks = 0;
    int g_autoHoldLeft = 0;
    bool g_autoDownP1 = false;
    bool g_autoDownP2 = false;
    int g_stepsQueued = 0;
    double g_tpsRemainder = 0.0;
    bool g_audioFrozen = false;
    bool g_audioPitchApplied = false;
    int g_presetIndex = 0;

    class NebulaMenu;
    NebulaMenu* g_menu = nullptr;
    PlayLayer* g_currentPlayLayer = nullptr;

    inline PlayLayer* currentPlayLayer() { return g_currentPlayLayer; }

    void releaseAutoClickInputs(GJBaseGameLayer* layer) {
        if (!layer) {
            g_autoDownP1 = false;
            g_autoDownP2 = false;
            g_autoHoldLeft = 0;
            return;
        }
        const bool wasInjecting = g_injectingMacro;
        g_injectingMacro = true;
        if (g_autoDownP1) layer->handleButton(false, 1, true);
        if (g_autoDownP2) layer->handleButton(false, 1, false);
        g_injectingMacro = wasInjecting;
        g_autoDownP1 = false;
        g_autoDownP2 = false;
        g_autoHoldLeft = 0;
    }

    void toggleMenu();
    void refreshMenu();
    void switchStartPos(int direction);
    void instantComplete();
    void startOrStopRecording();
    void startMacroPlayback();
    void stopMacroPlayback();
    void toggleSetting(char const* key);
    void cycleSpeedMultiplier();
    void saveCustomProfile();
    void loadCustomProfile();
    void cycleTpsTarget();
    void applyPreset(int preset);
    void updateFrameInterval();
    void markCurrentAttemptCheated();
    bool isGameplayCheatEnabled();

    std::filesystem::path savePath(std::string const& filename) {
        auto base = std::filesystem::path(Mod::get()->getSaveDir().string());
        std::error_code ec;
        std::filesystem::create_directories(base, ec);
        return base / filename;
    }

    void setAudioFrozen(bool frozen) {
        if (frozen == g_audioFrozen) return;
        auto audio = FMODAudioEngine::get();
        if (!audio || !audio->m_globalChannel) {
            // The previous channel may have been destroyed while a level was unloading.
            g_audioFrozen = false;
            return;
        }
        audio->m_globalChannel->setPaused(frozen);
        g_audioFrozen = frozen;
    }

    void restoreAudioOverrides() {
        setAudioFrozen(false);
        if (g_audioPitchApplied) {
            if (auto audio = FMODAudioEngine::get(); audio && audio->m_globalChannel) {
                audio->m_globalChannel->setPitch(1.f);
            }
            g_audioPitchApplied = false;
        }
    }

    void updateFrameInterval() {
        auto director = CCDirector::sharedDirector();
        if (!director) return;
        if (g_originalFrameInterval <= 0.0) g_originalFrameInterval = 1.0 / 60.0;

        double interval = g_originalFrameInterval;
        if (getBool("fps-bypass")) {
            double target = std::clamp(getNumber("fps-target"), 60.0, 360.0);
            interval = 1.0 / target;
        }
        if (std::abs(director->getAnimationInterval() - interval) > 0.000001) {
            director->setAnimationInterval(interval);
        }
    }

    std::string macroFile() {
        return savePath("last-macro.csv").string();
    }

    bool saveMacro() {
        std::ofstream out(macroFile(), std::ios::trunc);
        if (!out) return false;
        out << "# NEBULA_MACRO_V1\n";
        for (auto const& event : g_macro) {
            out << event.frame << ',' << (event.down ? 1 : 0) << ','
                << event.button << ',' << (event.player1 ? 1 : 0) << '\n';
        }
        return out.good();
    }

    bool loadMacro() {
        std::ifstream in(macroFile());
        if (!in) return false;

        std::vector<MacroEvent> loaded;
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::stringstream row(line);
            std::string part;
            MacroEvent event;
            try {
                if (!std::getline(row, part, ',')) continue;
                event.frame = std::stoll(part);
                if (!std::getline(row, part, ',')) continue;
                event.down = std::stoi(part) != 0;
                if (!std::getline(row, part, ',')) continue;
                event.button = std::stoi(part);
                if (!std::getline(row, part, ',')) continue;
                event.player1 = std::stoi(part) != 0;
            } catch (...) {
                continue;
            }
            if (event.frame < 0 || event.button < 0 || event.button > 8) continue;
            loaded.push_back(event);
        }
        if (loaded.empty()) return false;
        std::stable_sort(loaded.begin(), loaded.end(), [](auto const& a, auto const& b) {
            return a.frame < b.frame;
        });
        g_macro = std::move(loaded);
        return true;
    }

    constexpr std::array<char const*, 24> kProfileBoolKeys = {
        "noclip", "speedhack", "speed-audio", "jump-hack", "autoclicker",
        "autoclick-player2", "fps-bypass", "tps-bypass", "frame-stepper", "safe-mode",
        "show-hitboxes", "hitboxes-on-death", "no-particles", "mute-sfx",
        "mute-death-sound", "no-death-effect", "no-camera-shake", "no-mirror",
        "no-glow", "no-transition", "startpos-switcher", "auto-practice",
        "accurate-percent", "hide-attempts"
    };

    bool saveCustomProfileFile() {
        std::ofstream out(savePath("custom-profile.ini"), std::ios::trunc);
        if (!out) return false;
        out << "# NEBULA_CUSTOM_PROFILE_V1\n";
        for (auto key : kProfileBoolKeys) {
            out << key << '=' << (getBool(key) ? 1 : 0) << '\n';
        }
        out << "speed-multiplier=" << getNumber("speed-multiplier") << '\n';
        out << "autoclick-cps=" << getNumber("autoclick-cps") << '\n';
        out << "fps-target=" << getNumber("fps-target") << '\n';
        out << "tps-target=" << getNumber("tps-target") << '\n';
        out << "autoclick-hold=" << getNumber("autoclick-hold") << '\n';
        return out.good();
    }

    bool loadCustomProfileFile() {
        std::ifstream in(savePath("custom-profile.ini"));
        if (!in) return false;
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') continue;
            auto split = line.find('=');
            if (split == std::string::npos) continue;
            auto key = line.substr(0, split);
            auto value = line.substr(split + 1);
            if (std::find(kProfileBoolKeys.begin(), kProfileBoolKeys.end(), key) != kProfileBoolKeys.end()) {
                setBool(key.c_str(), value == "1" || value == "true");
            } else if (key == "speed-multiplier" || key == "autoclick-cps" ||
                       key == "fps-target" || key == "tps-target" || key == "autoclick-hold") {
                try {
                    auto number = std::stod(value);
                    if (key == "speed-multiplier") setNumber(key.c_str(), std::clamp(number, 0.25, 3.0));
                    if (key == "autoclick-cps") setNumber(key.c_str(), std::clamp(number, 1.0, 60.0));
                    if (key == "fps-target") setNumber(key.c_str(), std::clamp(number, 60.0, 360.0));
                    if (key == "tps-target") setNumber(key.c_str(), std::clamp(number, 240.0, 1000.0));
                    if (key == "autoclick-hold") setNumber(key.c_str(), std::clamp(number, 1.0, 8.0));
                } catch (...) {}
            }
        }
        updateFrameInterval();
        g_tpsRemainder = 0.0;
        refreshMenu();
        return true;
    }

    bool isGameplayCheatEnabled() {
        return getBool("noclip") || getBool("speedhack") || getBool("jump-hack") ||
            getBool("autoclicker") || getBool("fps-bypass") || getBool("tps-bypass") || getBool("frame-stepper") ||
            getBool("show-hitboxes") || g_playingMacro;
    }

    void markCurrentAttemptCheated();

    class NebulaMenu final : public CCLayer {
    public:
        CCLayerColor* m_panel = nullptr;
        CCMenu* m_content = nullptr;
        int m_page = 0;

        ~NebulaMenu() override {
            if (g_menu == this) g_menu = nullptr;
        }

        static NebulaMenu* create() {
            auto ret = new NebulaMenu();
            if (ret && ret->init()) {
                ret->autorelease();
                g_menu = ret;
                return ret;
            }
            delete ret;
            return nullptr;
        }

        bool init() override {
            if (!CCLayer::init()) return false;
            auto win = CCDirector::sharedDirector()->getWinSize();
            auto dim = CCLayerColor::create(ccc4(0, 0, 0, 165));
            if (dim) this->addChild(dim, -1);

            constexpr float width = 590.f;
            constexpr float height = 420.f;
            m_panel = CCLayerColor::create(ccc4(14, 20, 34, 248), width, height);
            if (!m_panel) return false;
            m_panel->setPosition({ (win.width - width) / 2.f, (win.height - height) / 2.f });
            this->addChild(m_panel, 1);

            auto title = CCLabelBMFont::create("NEBULA MENU", "goldFont.fnt");
            if (title) {
                title->setScale(0.88f);
                title->setPosition({ width / 2.f, height - 31.f });
                m_panel->addChild(title);
            }
            auto subtitle = CCLabelBMFont::create("GAMEPLAY  /  VISUALS  /  TOOLS", "chatFont.fnt");
            if (subtitle) {
                subtitle->setScale(0.58f);
                subtitle->setColor(ccc3(135, 183, 255));
                subtitle->setPosition({ width / 2.f, height - 55.f });
                m_panel->addChild(subtitle);
            }

            auto tabs = CCMenu::create();
            if (!tabs) return false;
            tabs->setPosition({ width / 2.f, height - 88.f });
            m_panel->addChild(tabs);
            addButton(tabs, "GAMEPLAY", -150.f, 0.f, 100);
            addButton(tabs, "VISUALS", 0.f, 0.f, 101);
            addButton(tabs, "TOOLS", 150.f, 0.f, 102);
            addButton(tabs, "X", 265.f, 173.f, 999);

            auto footer = CCLabelBMFont::create(
                "F6 MENU | F1 COMPLETE | F2/F3 STARTPOS | F4 RECORD | F5 REPLAY",
                "chatFont.fnt"
            );
            if (footer) {
                footer->setScale(0.50f);
                footer->setColor(ccc3(165, 178, 200));
                footer->setPosition({ width / 2.f, 19.f });
                m_panel->addChild(footer);
            }
            auto note = CCLabelBMFont::create("Safe Mode marks cheat-assisted attempts as practice.", "chatFont.fnt");
            if (note) {
                note->setScale(0.48f);
                note->setColor(ccc3(255, 181, 115));
                note->setPosition({ width / 2.f, 5.f });
                m_panel->addChild(note);
            }
            rebuildContent();
            return true;
        }

        void addButton(CCMenu* menu, std::string const& text, float x, float y, int tag) {
            auto label = CCLabelBMFont::create(text.c_str(), "bigFont.fnt");
            if (!label) return;
            label->setScale(0.48f);
            label->setColor(ccc3(225, 235, 255));
            auto item = CCMenuItemSpriteExtra::create(label, this, menu_selector(NebulaMenu::onAction));
            if (!item) return;
            item->setTag(tag);
            item->setPosition({ x, y });
            menu->addChild(item);
        }

        std::string stateLabel(char const* title, char const* setting) {
            return std::string(title) + (getBool(setting) ? "  [ON]" : "  [OFF]");
        }

        void rebuildContent() {
            if (m_content) {
                m_content->removeFromParentAndCleanup(true);
                m_content = nullptr;
            }
            m_content = CCMenu::create();
            if (!m_content) return;
            m_content->setPosition({ 295.f, 184.f });
            m_panel->addChild(m_content, 3);

            auto put = [this](std::string const& text, float x, float y, int tag) {
                addButton(m_content, text, x, y, tag);
            };
            constexpr float left = -145.f;
            constexpr float right = 145.f;
            constexpr float row0 = 105.f;
            constexpr float row1 = 57.f;
            constexpr float row2 = 9.f;
            constexpr float row3 = -39.f;
            constexpr float row4 = -87.f;
            constexpr float row5 = -135.f;

            if (m_page == 0) {
                put(stateLabel("NOCLIP  F7", "noclip"), left, row0, 1);
                put(stateLabel("SPEEDHACK  F8", "speedhack"), right, row0, 2);
                {
                    char value[80]{};
                    std::snprintf(value, sizeof(value), "SPEED MULTIPLIER  x%.2f  F9", getNumber("speed-multiplier"));
                    put(value, left, row1, 3);
                }
                put(stateLabel("AUTO CLICKER  F11", "autoclicker"), right, row1, 4);
                put(stateLabel("FPS BYPASS", "fps-bypass"), left, row2, 5);
                put(stateLabel("FRAME STEPPER", "frame-stepper"), right, row2, 6);
                put(stateLabel("SAFE MODE", "safe-mode"), left, row3, 7);
                put("INSTANT COMPLETE  F1", right, row3, 8);
                put(stateLabel("JUMP HACK", "jump-hack"), left, row4, 9);
                put(stateLabel("AUTO PRACTICE", "auto-practice"), right, row4, 10);
                put(stateLabel("TPS BYPASS", "tps-bypass"), left, row5, 32);
                put(stateLabel("SPEED AUDIO", "speed-audio"), right, row5, 33);
            } else if (m_page == 1) {
                put(stateLabel("SHOW HITBOXES  F10", "show-hitboxes"), left, row0, 11);
                put(stateLabel("HITBOXES ON DEATH", "hitboxes-on-death"), right, row0, 12);
                put(stateLabel("NO PARTICLES", "no-particles"), left, row1, 13);
                put(stateLabel("MUTE LEVEL SFX", "mute-sfx"), right, row1, 14);
                put(stateLabel("NO DEATH EFFECT", "no-death-effect"), left, row2, 15);
                put(stateLabel("MUTE DEATH SOUND", "mute-death-sound"), right, row2, 16);
                put(stateLabel("NO CAMERA SHAKE", "no-camera-shake"), left, row3, 17);
                put(stateLabel("NO MIRROR EFFECT", "no-mirror"), right, row3, 18);
                put(stateLabel("NO GLOW SHINE", "no-glow"), left, row4, 19);
                put(stateLabel("ACCURATE PERCENT", "accurate-percent"), right, row4, 20);
                put(stateLabel("NO TRANSITIONS", "no-transition"), left, row5, 34);
                put(stateLabel("HIDE ATTEMPTS", "hide-attempts"), right, row5, 35);
            } else {
                put("STARTPOS PREVIOUS  F2", left, row0, 21);
                put("STARTPOS NEXT  F3", right, row0, 22);
                put(g_recording ? "STOP + SAVE MACRO  F4" : "RECORD MACRO  F4", left, row1, 23);
                put("PLAY LAST MACRO  F5", right, row1, 24);
                put("CYCLE PRESET", left, row2, 25);
                put("SAVE CUSTOM PROFILE", right, row2, 26);
                put("LOAD CUSTOM PROFILE", left, row3, 27);
                put("STEP ONE TICK", right, row3, 28);
                put("CLEAN SLAYER PRESET", left, row4, 30);
                put("FPS TARGET: " + std::to_string(static_cast<int>(getNumber("fps-target"))), right, row4, 31);
                put(g_playingMacro ? "STOP MACRO PLAYBACK" : "MACRO PLAYBACK STATUS", left, row5, 36);
                put("TPS TARGET: " + std::to_string(static_cast<int>(getNumber("tps-target"))), right, row5, 37);
            }
        }

        void refresh() { rebuildContent(); }

        void onAction(CCObject* sender) {
            auto node = static_cast<CCNode*>(sender);
            int tag = node->getTag();
            if (tag >= 100 && tag <= 102) {
                m_page = tag - 100;
                rebuildContent();
                return;
            }
            switch (tag) {
                case 999: this->close(); return;
                case 1: toggleSetting("noclip"); break;
                case 2: toggleSetting("speedhack"); break;
                case 3: cycleSpeedMultiplier(); break;
                case 4: toggleSetting("autoclicker"); break;
                case 5: toggleSetting("fps-bypass"); break;
                case 6: toggleSetting("frame-stepper"); break;
                case 7: toggleSetting("safe-mode"); break;
                case 8: instantComplete(); break;
                case 9: toggleSetting("jump-hack"); break;
                case 10: toggleSetting("auto-practice"); break;
                case 11: toggleSetting("show-hitboxes"); break;
                case 12: toggleSetting("hitboxes-on-death"); break;
                case 13: toggleSetting("no-particles"); break;
                case 14: toggleSetting("mute-sfx"); break;
                case 15: toggleSetting("no-death-effect"); break;
                case 16: toggleSetting("mute-death-sound"); break;
                case 17: toggleSetting("no-camera-shake"); break;
                case 18: toggleSetting("no-mirror"); break;
                case 19: toggleSetting("no-glow"); break;
                case 20: toggleSetting("accurate-percent"); break;
                case 21: switchStartPos(-1); break;
                case 22: switchStartPos(1); break;
                case 23: startOrStopRecording(); break;
                case 24: startMacroPlayback(); break;
                case 25: applyPreset((g_presetIndex + 1) % 3); break;
                case 26: saveCustomProfile(); break;
                case 27: loadCustomProfile(); break;
                case 28:
                    if (!getBool("frame-stepper")) {
                        setBool("frame-stepper", true);
                        markCurrentAttemptCheated();
                    }
                    g_stepsQueued = std::min(g_stepsQueued + 1, 8);
                    break;
                case 30: applyPreset(0); break;
                case 31:
                    setNumber("fps-target", getNumber("fps-target") >= 360.0 ? 60.0 : getNumber("fps-target") + 30.0);
                    updateFrameInterval();
                    break;
                case 32: toggleSetting("tps-bypass"); break;
                case 33: toggleSetting("speed-audio"); break;
                case 34: toggleSetting("no-transition"); break;
                case 35: toggleSetting("hide-attempts"); break;
                case 36: stopMacroPlayback(); break;
                case 37: cycleTpsTarget(); break;
                default: break;
            }
            rebuildContent();
        }

        void close() {
            if (g_menu == this) g_menu = nullptr;
            this->removeFromParentAndCleanup(true);
        }
    };

    void refreshMenu() {
        if (g_menu) g_menu->refresh();
    }

    void toggleMenu() {
        auto scene = CCDirector::sharedDirector()->getRunningScene();
        if (!scene) return;
        if (g_menu) {
            g_menu->close();
            return;
        }
        auto menu = NebulaMenu::create();
        if (menu) scene->addChild(menu, 10000);
    }

}

class $modify(NebulaPlayLayer, PlayLayer) {
    struct Fields {
        std::vector<StartPosObject*> startPositions;
        int startPosIndex = -1;
        bool hitboxesWereEnabled = false;
        bool hitboxesOwned = false;
        bool cheatedThisAttempt = false;
        bool forcedTestMode = false;
        bool testModeBefore = false;
        bool attemptLabelVisibilityCaptured = false;
        bool attemptLabelWasVisible = true;
    };

    void markCheated() {
        auto fields = m_fields.self();
        fields->cheatedThisAttempt = true;
        if (nebula::getBool("safe-mode")) {
            if (!fields->forcedTestMode) {
                fields->testModeBefore = m_isTestMode;
                fields->forcedTestMode = true;
            }
            m_isTestMode = true;
        }
    }

    void switchStartPos(int direction) {
        auto fields = m_fields.self();
        if (!nebula::getBool("startpos-switcher") || fields->startPositions.empty()) return;
        if (m_isPaused || m_levelEndAnimationStarted) return;

        int count = static_cast<int>(fields->startPositions.size());
        int next = fields->startPosIndex + direction;
        if (next < -1) next = count - 1;
        if (next >= count) next = -1;
        fields->startPosIndex = next;

        auto startPos = next < 0 ? nullptr : fields->startPositions[static_cast<std::size_t>(next)];
        this->stopActionByTag(0x10);
        if (m_isPracticeMode) this->removeAllCheckpoints();
        nebula::g_tpsRemainder = 0.0;
        m_extraDelta = 0.0;
        m_isTestMode = startPos != nullptr;
        this->setStartPosObject(startPos);
        this->resetLevelFromStart();
        this->startMusic();
        if (startPos) this->markCheated();
        log::info("NEBULA: StartPos {}/{}", next + 1, count);
    }

    void addObject(GameObject* object) {
        PlayLayer::addObject(object);
        if (!object || object->m_objectID != 31) return;
        auto fields = m_fields.self();
        auto startPos = static_cast<StartPosObject*>(object);
        if (std::find(fields->startPositions.begin(), fields->startPositions.end(), startPos) == fields->startPositions.end()) {
            fields->startPositions.push_back(startPos);
        }
    }

    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        nebula::g_currentPlayLayer = this;
        auto fields = m_fields.self();
        std::stable_sort(fields->startPositions.begin(), fields->startPositions.end(), [](auto a, auto b) {
            return a->getPositionX() < b->getPositionX();
        });
        fields->startPosIndex = -1;
        nebula::g_tpsRemainder = 0.0;
        m_extraDelta = 0.0;
        for (std::size_t i = 0; i < fields->startPositions.size(); ++i) {
            if (fields->startPositions[i] == m_startPosObject) {
                fields->startPosIndex = static_cast<int>(i);
                break;
            }
        }
        if (nebula::getBool("auto-practice") && !m_isPracticeMode) {
            this->togglePracticeMode(true);
        }
    }

    void updateProgressbar() {
        PlayLayer::updateProgressbar();
        if (nebula::getBool("accurate-percent") && m_percentageLabel) {
            auto percent = std::clamp(this->getCurrentPercent(), 0.f, 100.f);
            char text[32]{};
            std::snprintf(text, sizeof(text), "%.2f%%", percent);
            m_percentageLabel->setString(text);
        }
    }

    void resetLevel() {
        auto fields = m_fields.self();
        // A reset starts a new attempt: close and save any in-progress recording
        // so timestamps from two attempts are never mixed into one macro.
        if (nebula::g_recording) {
            nebula::g_recording = false;
            if (!nebula::g_macro.empty()) {
                log::info("NEBULA: saved partial macro on reset: {}", nebula::saveMacro() ? "OK" : "FAILED");
            }
        }
        // Restore the mode that existed before NEBULA forced test mode, then let
        // the game's own reset logic run. Re-apply Safe Mode to the new attempt below.
        if (fields->forcedTestMode) {
            m_isTestMode = fields->testModeBefore;
            fields->forcedTestMode = false;
        }
        PlayLayer::resetLevel();
        fields->cheatedThisAttempt = false;
        if (nebula::isGameplayCheatEnabled()) markCheated();
        nebula::releaseAutoClickInputs(static_cast<GJBaseGameLayer*>(this));
        nebula::g_lastAutoTick = -1;
        nebula::g_autoTicks = 0;
        nebula::g_tpsRemainder = 0.0;
        m_extraDelta = 0.0;
        if (nebula::g_playingMacro) {
            nebula::g_playbackStartFrame = static_cast<std::int64_t>(m_gameState.m_currentProgress);
            m_isTestMode = true;
        }
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (nebula::getBool("noclip") && object != m_anticheatSpike) {
            markCheated();
            return;
        }
        PlayLayer::destroyPlayer(player, object);
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        auto fields = m_fields.self();

        if (nebula::isGameplayCheatEnabled()) markCheated();
        if (nebula::getBool("safe-mode") && fields->cheatedThisAttempt) {
            if (!fields->forcedTestMode) {
                fields->testModeBefore = m_isTestMode;
                fields->forcedTestMode = true;
            }
            m_isTestMode = true;
        } else if (!nebula::getBool("safe-mode") && fields->forcedTestMode) {
            m_isTestMode = fields->testModeBefore;
            fields->forcedTestMode = false;
        }

        if (m_attemptLabel) {
            if (nebula::getBool("hide-attempts")) {
                if (!fields->attemptLabelVisibilityCaptured) {
                    fields->attemptLabelWasVisible = m_attemptLabel->isVisible();
                    fields->attemptLabelVisibilityCaptured = true;
                }
                m_attemptLabel->setVisible(false);
            } else if (fields->attemptLabelVisibilityCaptured) {
                m_attemptLabel->setVisible(fields->attemptLabelWasVisible);
                fields->attemptLabelVisibilityCaptured = false;
            }
        }

        bool wantHitboxes = nebula::getBool("show-hitboxes") ||
            (nebula::getBool("hitboxes-on-death") && m_player1 && m_player1->m_isDead);
        if (wantHitboxes) {
            if (!fields->hitboxesOwned) {
                fields->hitboxesWereEnabled = m_isDebugDrawEnabled;
                fields->hitboxesOwned = true;
            }
            m_isDebugDrawEnabled = true;
            if (m_debugDrawNode) m_debugDrawNode->setVisible(true);
            this->updateDebugDraw();
        } else if (fields->hitboxesOwned) {
            m_isDebugDrawEnabled = fields->hitboxesWereEnabled;
            if (m_debugDrawNode) {
                if (!fields->hitboxesWereEnabled) m_debugDrawNode->clear();
                m_debugDrawNode->setVisible(fields->hitboxesWereEnabled);
            }
            fields->hitboxesOwned = false;
        }
    }

    void cleanupNebulaOverrides() {
        auto fields = m_fields.self();
        // Intentionally keep m_isTestMode forced for the current attempt. The
        // game may persist the run while PlayLayer::onQuit executes; restoring
        // it before that call could allow a cheat-assisted attempt to be saved
        // as a normal run. A new reset will re-evaluate the Safe Mode state.
        if (fields->hitboxesOwned) {
            m_isDebugDrawEnabled = fields->hitboxesWereEnabled;
            if (m_debugDrawNode) {
                if (!fields->hitboxesWereEnabled) m_debugDrawNode->clear();
                m_debugDrawNode->setVisible(fields->hitboxesWereEnabled);
            }
            fields->hitboxesOwned = false;
        }
        if (fields->attemptLabelVisibilityCaptured && m_attemptLabel) {
            m_attemptLabel->setVisible(fields->attemptLabelWasVisible);
            fields->attemptLabelVisibilityCaptured = false;
        }
    }

    void onQuit() {
        if (nebula::g_menu) nebula::toggleMenu();
        nebula::stopMacroPlayback();
        if (nebula::g_recording) {
            nebula::g_recording = false;
            if (!nebula::g_macro.empty()) {
                log::info("NEBULA: saved partial macro on exit: {}", nebula::saveMacro() ? "OK" : "FAILED");
            }
        }
        nebula::releaseAutoClickInputs(static_cast<GJBaseGameLayer*>(this));
        nebula::restoreAudioOverrides();
        cleanupNebulaOverrides();
        PlayLayer::onQuit();
        if (nebula::g_currentPlayLayer == this) nebula::g_currentPlayLayer = nullptr;
        nebula::g_tpsRemainder = 0.0;
        m_extraDelta = 0.0;
    }
};

namespace nebula {
    void markCurrentAttemptCheated() {
        if (auto play = currentPlayLayer()) static_cast<::NebulaPlayLayer*>(play)->markCheated();
    }

    void switchStartPos(int direction) {
        if (auto play = currentPlayLayer()) static_cast<::NebulaPlayLayer*>(play)->switchStartPos(direction);
    }

    void instantComplete() {
        auto play = nebula::currentPlayLayer();
        if (!play) {
            log::warn("NEBULA: Instant Complete can only be used inside a level");
            return;
        }
        markCurrentAttemptCheated();
        play->m_isTestMode = true;
        play->levelComplete();
    }

    void startOrStopRecording() {
        auto play = nebula::currentPlayLayer();
        if (!play) {
            log::warn("NEBULA: Macro recording requires an active level");
            return;
        }
        if (!g_recording) {
            if (g_playingMacro) stopMacroPlayback();
            g_macro.clear();
            g_recordStartFrame = static_cast<std::int64_t>(play->m_gameState.m_currentProgress);
            g_recording = true;
            g_playingMacro = false;
            log::info("NEBULA: macro recording started");
        } else {
            g_recording = false;
            log::info("NEBULA: macro recording stopped ({} events, save {})",
                g_macro.size(), saveMacro() ? "OK" : "FAILED");
        }
        refreshMenu();
    }

    void startMacroPlayback() {
        auto play = currentPlayLayer();
        if (!play) {
            log::warn("NEBULA: Macro playback requires an active level");
            return;
        }
        if (g_playingMacro) {
            stopMacroPlayback();
            return;
        }
        if (!loadMacro()) {
            log::warn("NEBULA: no valid last-macro.csv found; record a macro first");
            return;
        }
        g_recording = false;
        g_macroPressedP1.fill(false);
        g_macroPressedP2.fill(false);
        g_playingMacro = true;
        g_macroCursor = 0;
        markCurrentAttemptCheated();
        play->m_isTestMode = true;
        play->resetLevel();
        g_playbackStartFrame = static_cast<std::int64_t>(play->m_gameState.m_currentProgress);
        log::info("NEBULA: replay started ({} events)", g_macro.size());
        refreshMenu();
    }

    void stopMacroPlayback() {
        auto play = currentPlayLayer();
        if (play && g_playingMacro) {
            auto layer = static_cast<GJBaseGameLayer*>(play);
            const bool wasInjecting = g_injectingMacro;
            g_injectingMacro = true;
            for (std::size_t button = 0; button < g_macroPressedP1.size(); ++button) {
                if (g_macroPressedP1[button]) layer->handleButton(false, static_cast<int>(button), true);
                if (g_macroPressedP2[button]) layer->handleButton(false, static_cast<int>(button), false);
            }
            g_injectingMacro = wasInjecting;
        }
        g_macroPressedP1.fill(false);
        g_macroPressedP2.fill(false);
        g_playingMacro = false;
        g_macroCursor = 0;
        refreshMenu();
    }

    void applyPreset(int preset) {
        preset = ((preset % 3) + 3) % 3;
        g_presetIndex = preset;
        for (auto key : kProfileBoolKeys) setBool(key, false);

        // Clean Slayer: remove visual clutter while preserving game audio and trails.
        setBool("no-particles", true);
        setBool("mute-sfx", true);
        setBool("mute-death-sound", true);
        setBool("no-death-effect", true);
        setBool("no-camera-shake", true);
        setBool("no-mirror", true);
        setBool("no-glow", true);
        setBool("no-transition", true);
        setBool("safe-mode", true);

        if (preset == 1) {
            setBool("show-hitboxes", true);
            setBool("hitboxes-on-death", true);
            setBool("startpos-switcher", true);
            setBool("auto-practice", true);
            setBool("accurate-percent", true);
        } else if (preset == 2) {
            setBool("noclip", true);
            setBool("speedhack", true);
            setBool("speed-audio", true);
            setBool("jump-hack", true);
            setBool("show-hitboxes", true);
            setBool("hitboxes-on-death", true);
            setBool("autoclicker", true);
            setBool("fps-bypass", true);
            setBool("tps-bypass", true);
            setBool("startpos-switcher", true);
            setBool("auto-practice", true);
            setNumber("speed-multiplier", 1.5);
            setNumber("autoclick-cps", 12.0);
            setNumber("tps-target", 360.0);
        }
        updateFrameInterval();
        if (getBool("auto-practice")) {
            if (auto play = currentPlayLayer(); play && !play->m_isPracticeMode) {
                play->togglePracticeMode(true);
            }
        }
        if (isGameplayCheatEnabled()) markCurrentAttemptCheated();
        refreshMenu();
    }

    void cycleTpsTarget() {
        constexpr std::array<double, 9> values = {
            240.0, 300.0, 360.0, 420.0, 480.0, 600.0, 720.0, 900.0, 1000.0
        };
        auto current = getNumber("tps-target");
        std::size_t next = 0;
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (std::abs(values[i] - current) < 0.01) {
                next = (i + 1) % values.size();
                break;
            }
        }
        setNumber("tps-target", values[next]);
        g_tpsRemainder = 0.0;
        if (auto play = currentPlayLayer()) play->m_extraDelta = 0.0;
        refreshMenu();
    }

    void cycleSpeedMultiplier() {
        constexpr std::array<double, 9> values = {
            0.50, 0.75, 1.00, 1.25, 1.50, 1.75, 2.00, 2.50, 3.00
        };
        auto current = getNumber("speed-multiplier");
        std::size_t next = 0;
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (std::abs(values[i] - current) < 0.01) {
                next = (i + 1) % values.size();
                break;
            }
        }
        setNumber("speed-multiplier", values[next]);
        refreshMenu();
    }

    void toggleSetting(char const* key) {
        bool enabled = !getBool(key);
        setBool(key, enabled);
        auto name = std::string_view(key);
        if (name == "fps-bypass") updateFrameInterval();
        if ((name == "autoclicker" || name == "autoclick-player2") && !enabled) {
            if (auto play = currentPlayLayer()) {
                releaseAutoClickInputs(static_cast<GJBaseGameLayer*>(play));
            }
        }
        if (name == "auto-practice" && enabled) {
            if (auto play = currentPlayLayer(); play && !play->m_isPracticeMode) {
                play->togglePracticeMode(true);
            }
        }
        if (name == "noclip" || name == "speedhack" || name == "jump-hack" ||
            name == "autoclicker" || name == "fps-bypass" || name == "tps-bypass" ||
            name == "frame-stepper" || name == "show-hitboxes") {
            if (enabled) markCurrentAttemptCheated();
        }
        if (name == "frame-stepper" && !enabled) {
            g_stepsQueued = 0;
            setAudioFrozen(false);
        }
        refreshMenu();
    }
}

class $modify(NebulaScheduler, CCScheduler) {
    void update(float dt) {
        using namespace nebula;
        auto play = currentPlayLayer();
        float speed = 1.f;
        bool speedActive = play && getBool("speedhack");
        if (speedActive) {
            speed = static_cast<float>(std::clamp(getNumber("speed-multiplier"), 0.25, 3.0));
        }

        auto audio = (speedActive || g_audioPitchApplied) ? FMODAudioEngine::get() : nullptr;
        if (audio && audio->m_globalChannel) {
            if (speedActive && getBool("speed-audio")) {
                audio->m_globalChannel->setPitch(speed);
                g_audioPitchApplied = true;
            } else if (g_audioPitchApplied) {
                audio->m_globalChannel->setPitch(1.f);
                g_audioPitchApplied = false;
            }
        }

        if (!play || !getBool("frame-stepper")) setAudioFrozen(false);
        CCScheduler::update(dt * speed);
    }
};

class $modify(NebulaBaseGameLayer, GJBaseGameLayer) {
    bool isNebulaPlayLayer() {
        auto play = nebula::currentPlayLayer();
        return play && static_cast<GJBaseGameLayer*>(play) == this;
    }

    void update(float dt) {
        using namespace nebula;
        if (!isNebulaPlayLayer()) {
            GJBaseGameLayer::update(dt);
            return;
        }

        if (getBool("frame-stepper")) {
            setAudioFrozen(true);
            if (g_stepsQueued > 0) {
                --g_stepsQueued;
                const float stepDt = getBool("tps-bypass")
                    ? static_cast<float>(1.0 / std::clamp(getNumber("tps-target"), 240.0, 1000.0))
                    : (1.f / 240.f);
                GJBaseGameLayer::update(stepDt);
            }
            return;
        }

        if (g_audioFrozen) setAudioFrozen(false);
        if (!getBool("tps-bypass")) {
            g_tpsRemainder = 0.0;
            GJBaseGameLayer::update(dt);
            return;
        }

        const double targetTps = std::clamp(getNumber("tps-target"), 240.0, 1000.0);
        if (std::abs(targetTps - 240.0) < 0.01) {
            g_tpsRemainder = 0.0;
            GJBaseGameLayer::update(dt);
            return;
        }

        const double step = 1.0 / targetTps;
        const double accumulated = std::max(0.0, static_cast<double>(dt)) + g_tpsRemainder;
        int steps = static_cast<int>(std::floor(accumulated / step));
        steps = std::clamp(steps, 0, 64);
        if (steps == 0) {
            g_tpsRemainder = accumulated;
            return;
        }

        const auto started = std::chrono::steady_clock::now();
        int processed = 0;
        for (int i = 0; i < steps; ++i) {
            GJBaseGameLayer::update(static_cast<float>(step));
            ++processed;
            // Avoid a spiral of death when the selected TPS is too expensive.
            if (std::chrono::steady_clock::now() - started > std::chrono::milliseconds(14)) break;
        }
        g_tpsRemainder = std::max(0.0, accumulated - step * processed);
    }

    double getModifiedDelta(float dt) {
        using namespace nebula;
        if (!isNebulaPlayLayer() || !getBool("tps-bypass")) {
            return GJBaseGameLayer::getModifiedDelta(dt);
        }

        const double targetTps = std::clamp(getNumber("tps-target"), 240.0, 1000.0);
        if (std::abs(targetTps - 240.0) < 0.01) {
            return GJBaseGameLayer::getModifiedDelta(dt);
        }

        const double step = 1.0 / targetTps;
        if (m_resumeTimer > 0) {
            --m_resumeTimer;
            dt = 0.0f;
        }

        const double timeWarp = m_gameState.m_timeWarp <= 1.0f
            ? std::max(0.0, static_cast<double>(m_gameState.m_timeWarp)) : 1.0;
        if (timeWarp <= 0.0) {
            m_extraDelta = 0.0;
            return 0.0;
        }
        const double warpedStep = timeWarp * step;
        const double accumulated = static_cast<double>(dt) + m_extraDelta;
        const double count = std::round(accumulated / warpedStep);
        const double adjusted = count * warpedStep;
        m_extraDelta = accumulated - adjusted;
        return adjusted;
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
        using namespace nebula;
        if (!g_recording || g_injectingMacro || !isNebulaPlayLayer()) return;
        if (!m_player1 || m_player1->m_isDead || m_levelEndAnimationStarted) return;
        auto frame = static_cast<std::int64_t>(m_gameState.m_currentProgress) - g_recordStartFrame;
        if (frame < 0) frame = 0;
        g_macro.push_back({ frame, down, button, isPlayer1 });
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        using namespace nebula;
        if (!isNebulaPlayLayer()) return;

        auto tick = static_cast<std::int64_t>(m_gameState.m_currentProgress);
        if (g_playingMacro) {
            if (!m_player1 || m_player1->m_isDead || m_levelEndAnimationStarted) {
                stopMacroPlayback();
            } else {
                auto relative = std::max<std::int64_t>(0, tick - g_playbackStartFrame);
                g_injectingMacro = true;
                while (g_macroCursor < g_macro.size() && g_macro[g_macroCursor].frame <= relative) {
                    auto const& event = g_macro[g_macroCursor++];
                    this->handleButton(event.down, event.button, event.player1);
                    if (event.button >= 0 && event.button < 9) {
                        auto index = static_cast<std::size_t>(event.button);
                        (event.player1 ? g_macroPressedP1 : g_macroPressedP2)[index] = event.down;
                    }
                }
                g_injectingMacro = false;
                if (g_macroCursor >= g_macro.size()) {
                    stopMacroPlayback();
                }
            }
        }

        if (tick == g_lastAutoTick) return;
        g_lastAutoTick = tick;

        if (g_autoHoldLeft > 0) {
            --g_autoHoldLeft;
        }
        // Always release inputs that NEBULA itself pressed, even if the user
        // disabled Player 2 or the clicker while a hold was in progress.
        if (g_autoHoldLeft <= 0 || !getBool("autoclicker") || g_playingMacro) {
            releaseAutoClickInputs(this);
        } else if (!getBool("autoclick-player2") && g_autoDownP2) {
            const bool wasInjecting = g_injectingMacro;
            g_injectingMacro = true;
            this->handleButton(false, 1, false);
            g_injectingMacro = wasInjecting;
            g_autoDownP2 = false;
        }

        if (!getBool("autoclicker") || g_playingMacro) return;
        markCurrentAttemptCheated();
        auto cps = std::clamp(getNumber("autoclick-cps"), 1.0, 60.0);
        const double ticksPerSecond = getBool("tps-bypass")
            ? std::clamp(getNumber("tps-target"), 240.0, 1000.0) : 240.0;
        int period = std::max(2, static_cast<int>(std::round(ticksPerSecond / cps)));
        int holdTicks = std::clamp(static_cast<int>(std::round(getNumber("autoclick-hold"))), 1, period - 1);
        if (++g_autoTicks % period == 0 && g_autoHoldLeft == 0) {
            const bool wasInjecting = g_injectingMacro;
            g_injectingMacro = true;
            this->handleButton(true, 1, true);
            g_autoDownP1 = true;
            if (getBool("autoclick-player2") && m_levelSettings && m_levelSettings->m_twoPlayerMode) {
                this->handleButton(true, 1, false);
                g_autoDownP2 = true;
            }
            g_injectingMacro = wasInjecting;
            g_autoHoldLeft = holdTicks;
        }
    }

    void toggleFlipped(bool flip, bool noEffects) {
        if (nebula::getBool("no-mirror")) flip = false;
        GJBaseGameLayer::toggleFlipped(flip, noEffects);
    }

    void shakeCamera(float duration, float strength, float interval) {
        if (nebula::getBool("no-camera-shake")) return;
        GJBaseGameLayer::shakeCamera(duration, strength, interval);
    }
};

class $modify(NebulaPlayerObject, PlayerObject) {
    bool pushButton(PlayerButton button) {
        auto play = nebula::currentPlayLayer();
        bool isGamePlayer = play && (this == play->m_player1 || this == play->m_player2);
        if (isGamePlayer && button == PlayerButton::Jump && nebula::getBool("jump-hack")) {
            m_isOnGround = true;
            m_isOnGround2 = true;
            nebula::markCurrentAttemptCheated();
        }
        return PlayerObject::pushButton(button);
    }

    void playDeathEffect() {
        if (nebula::getBool("no-death-effect")) return;
        PlayerObject::playDeathEffect();
    }
};

class $modify(NebulaGameObject, GameObject) {
    void playShineEffect() {
        if (nebula::getBool("no-glow")) return;
        GameObject::playShineEffect();
    }
};

class $modify(NebulaAudio, FMODAudioEngine) {
    int playEffect(gd::string path) {
        auto pathView = std::string_view(path);
        if (nebula::currentPlayLayer() && nebula::getBool("mute-sfx")) return 0;
        if (nebula::currentPlayLayer() && nebula::getBool("mute-death-sound") &&
            pathView.find("explode_11") != std::string_view::npos) return 0;
        return FMODAudioEngine::playEffect(path);
    }

    int playEffect(gd::string path, float speed, float pitch, float volume) {
        auto pathView = std::string_view(path);
        if (nebula::currentPlayLayer() && nebula::getBool("mute-sfx")) return 0;
        if (nebula::currentPlayLayer() && nebula::getBool("mute-death-sound") &&
            pathView.find("explode_11") != std::string_view::npos) return 0;
        return FMODAudioEngine::playEffect(path, speed, pitch, volume);
    }
};

class $modify(NebulaTransitionFade, CCTransitionFade) {
    static CCTransitionFade* create(float duration, CCScene* scene) {
        auto adjusted = nebula::getBool("no-transition") ? 0.f : duration;
        return CCTransitionFade::create(adjusted, scene);
    }
};

#if NEBULA_HAS_PARTICLE_HOOK
class $modify(NebulaParticleSystem, CCParticleSystemQuad) {
    void draw() {
        if (nebula::currentPlayLayer() && nebula::getBool("no-particles")) return;
        CCParticleSystemQuad::draw();
    }
};
#endif

$on_mod(Loaded) {
    using namespace nebula;
    listenForSettingChanges("fps-bypass", [](bool) { updateFrameInterval(); });
    listenForSettingChanges("fps-target", [](double) { updateFrameInterval(); });
    listenForSettingChanges("auto-practice", [](bool enabled) {
        if (enabled) {
            if (auto play = currentPlayLayer(); play && !play->m_isPracticeMode) {
                play->togglePracticeMode(true);
            }
        }
    });
    listenForSettingChanges("frame-stepper", [](bool enabled) {
        g_tpsRemainder = 0.0;
        if (auto play = currentPlayLayer()) play->m_extraDelta = 0.0;
        if (!enabled) {
            g_stepsQueued = 0;
            setAudioFrozen(false);
        } else {
            markCurrentAttemptCheated();
        }
    });
    listenForSettingChanges("tps-bypass", [](bool enabled) {
        g_tpsRemainder = 0.0;
        if (auto play = currentPlayLayer()) play->m_extraDelta = 0.0;
        if (enabled) markCurrentAttemptCheated();
    });
    listenForSettingChanges("tps-target", [](double) {
        g_tpsRemainder = 0.0;
        if (auto play = currentPlayLayer()) play->m_extraDelta = 0.0;
    });
}

$on_game(Loaded) {
    using namespace nebula;
    auto director = CCDirector::sharedDirector();
    if (director) g_originalFrameInterval = director->getAnimationInterval();
    updateFrameInterval();

    auto bind = [](char const* id, auto callback, bool universal = false) {
        listenForKeybindSettingPresses(id, [callback, universal](Keybind const&, bool down, bool repeat, double) {
            if (!down || repeat) return;
            if (!universal && g_menu) return;
            callback();
        });
    };
    bind("keybind-open-menu", [] { toggleMenu(); }, true);
    bind("keybind-instant-complete", [] { instantComplete(); });
    bind("keybind-startpos-prev", [] { switchStartPos(-1); });
    bind("keybind-startpos-next", [] { switchStartPos(1); });
    bind("keybind-macro-record", [] { startOrStopRecording(); });
    bind("keybind-macro-play", [] { startMacroPlayback(); });
    bind("keybind-noclip", [] { toggleSetting("noclip"); });
    bind("keybind-speedhack", [] { toggleSetting("speedhack"); });
    bind("keybind-speed-cycle", [] { cycleSpeedMultiplier(); });
    bind("keybind-hitboxes", [] { toggleSetting("show-hitboxes"); });
    bind("keybind-autoclicker", [] { toggleSetting("autoclicker"); });
    bind("keybind-frame-stepper", [] {
        if (!getBool("frame-stepper")) {
            setBool("frame-stepper", true);
            markCurrentAttemptCheated();
        } else {
            g_stepsQueued = std::min(g_stepsQueued + 1, 8);
        }
        refreshMenu();
    });

    log::info("NEBULA v0.6.0 loaded for Geometry Dash 2.2091 / Geode 6.1.0");
#if !NEBULA_HAS_PARTICLE_HOOK
    log::warn("NEBULA: this Geode SDK does not expose CCParticleSystemQuad modify header; No Particles is unavailable in this build");
#endif
}

$on_mod(Unloaded) {
    if (nebula::g_menu) nebula::toggleMenu();
    nebula::stopMacroPlayback();
    if (auto play = nebula::currentPlayLayer()) {
        nebula::releaseAutoClickInputs(static_cast<GJBaseGameLayer*>(play));
        static_cast<::NebulaPlayLayer*>(play)->cleanupNebulaOverrides();
    }
    if (nebula::g_recording && !nebula::g_macro.empty()) {
        (void)nebula::saveMacro();
    }
    nebula::g_recording = false;
    auto director = CCDirector::sharedDirector();
    if (director && nebula::g_originalFrameInterval > 0.0) {
        director->setAnimationInterval(nebula::g_originalFrameInterval);
    }
    nebula::restoreAudioOverrides();
}
