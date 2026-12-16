#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/Notification.hpp>
#include <vector>
#include <string>
#include <fstream>
#include <cmath>
#include <algorithm>

using namespace geode::prelude;

enum class CounterMode {
    None,
    Record,
    Watch
};

struct ClickAction {
    int tick;
    double frame;
    bool down;
};

struct RowCounts {
    int r0_1 = 0;
    int r1_2 = 0;
    int r2_3 = 0;
    int r3_4 = 0;
    int r5_6 = 0;
    int r7_9 = 0;
    int r10_16 = 0;
    std::vector<double> deltas;

    void reset() {
        r0_1 = r1_2 = r2_3 = r3_4 = r5_6 = r7_9 = r10_16 = 0;
        deltas.clear();
    }

    void addDelta(double d) {
        double rounded = std::round(d * 100.0) / 100.0;
        deltas.push_back(rounded);

        if (rounded >= 0.0 && rounded <= 1.0) r0_1++;
        else if (rounded > 1.0 && rounded <= 2.0) r1_2++;
        else if (rounded > 2.0 && rounded <= 3.0) r2_3++;
        else if (rounded > 3.0 && rounded <= 4.0) r3_4++;
        else if (rounded >= 5.0 && rounded <= 6.0) r5_6++;
        else if (rounded >= 7.0 && rounded <= 9.0) r7_9++;
        else if (rounded >= 10.0 && rounded <= 16.0) r10_16++;
    }

    std::string formatRows() const {
        return fmt::format(
            "0-1: {}\n"
            "1-2: {}\n"
            "2-3: {}\n"
            "3-4: {}\n"
            "5-6: {}\n"
            "7-9: {}\n"
            "10-16: {}",
            r0_1, r1_2, r2_3, r3_4, r5_6, r7_9, r10_16
        );
    }
};

namespace CounterState {
    CounterMode mode = CounterMode::None;
    std::vector<ClickAction> currentClicks;
    std::vector<ClickAction> savedClicks;
    size_t playbackIndex = 0;
    bool loadedFromDisk = false;

    // Analysis state (supports Pause, Leave, and Resume Saved Analysis)
    bool isAnalyzing = false;
    bool analysisPaused = false;
    size_t analysisIndex = 0;
    double analysisPrevFrame = -1.0;
    RowCounts savedAnalysisRows;

    // Extra Mechanics
    bool hitboxesEnabled = false;
    bool frameStepperEnabled = false;
    bool stepOneFrameRequested = false;

    // Draggable ADM button position
    float admPosX = -1.f;
    float admPosY = -1.f;

    std::filesystem::path getSavePath() {
        return Mod::get()->getSaveDir() / "adm_recording_v115.txt";
    }

    void saveRecordingToDisk() {
        std::ofstream out(getSavePath().string());
        if (!out.is_open()) return;
        for (const auto& act : savedClicks) {
            out << fmt::format("{} {:.2f} {}\n", act.tick, act.frame, act.down ? 1 : 0);
        }
    }

    void loadRecordingFromDisk() {
        if (loadedFromDisk) return;
        loadedFromDisk = true;

        admPosX = Mod::get()->getSavedValue<float>("adm-pos-x", -1.f);
        admPosY = Mod::get()->getSavedValue<float>("adm-pos-y", -1.f);

        std::ifstream in(getSavePath().string());
        if (!in.is_open()) return;

        savedClicks.clear();
        int t = 0;
        double f = 0.0;
        int d = 0;
        while (in >> t >> f >> d) {
            savedClicks.push_back({t, f, d != 0});
        }
    }

    RowCounts computeRowsUpTo(const std::vector<ClickAction>& clicks, size_t maxCount) {
        RowCounts counts;
        double prevPressFrame = -1.0;
        size_t limit = std::min(clicks.size(), maxCount);

        for (size_t i = 0; i < limit; ++i) {
            if (clicks[i].down) {
                if (prevPressFrame >= 0.0) {
                    counts.addDelta(clicks[i].frame - prevPressFrame);
                } else {
                    counts.addDelta(clicks[i].frame);
                }
                prevPressFrame = clicks[i].frame;
            }
        }
        return counts;
    }

    std::vector<std::string> detectBotMods() {
        std::vector<std::string> found;
        std::vector<std::string> targets = {"xdbot", "eclipse", "silicate", "gdh", "jadelite"};

        for (auto* mod : Loader::get()->getAllMods()) {
            std::string idLower = mod->getID();
            std::string nameLower = mod->getName();
            std::transform(idLower.begin(), idLower.end(), idLower.begin(), ::tolower);
            std::transform(nameLower.begin(), nameLower.end(), nameLower.begin(), ::tolower);

            for (const auto& t : targets) {
                if (idLower.find(t) != std::string::npos || nameLower.find(t) != std::string::npos) {
                    found.push_back(fmt::format("{} ({})", mod->getName(), mod->isLoaded() ? "Active" : "Installed"));
                }
            }
        }
        return found;
    }
}

class CounterMenuPopup : public geode::Popup {
protected:
    CCLabelBMFont* m_statusLabel = nullptr;
    CCMenuItemSpriteExtra* m_pauseAnalyzeBtn = nullptr;
    CCMenuItemSpriteExtra* m_leaveAnalyzeBtn = nullptr;

    bool init() override {
        if (!Popup::init(400.f, 255.f)) return false;

        CounterState::loadRecordingFromDisk();
        this->setTitle("ADM Counter v1.1.5");

        auto menu = CCMenu::create();
        menu->setPosition({m_size.width / 2.f, m_size.height / 2.f});

        // Row 1: Record | Stop & Save
        auto recSpr = ButtonSprite::create("Record", "goldFont.fnt", "GJ_button_01.png", 0.7f);
        auto recBtn = CCMenuItemSpriteExtra::create(recSpr, this, menu_selector(CounterMenuPopup::onRecord));
        recBtn->setPosition({-85.f, 65.f});
        menu->addChild(recBtn);

        auto stopSaveSpr = ButtonSprite::create("Stop & Save", "goldFont.fnt", "GJ_button_06.png", 0.7f);
        auto stopSaveBtn = CCMenuItemSpriteExtra::create(stopSaveSpr, this, menu_selector(CounterMenuPopup::onStopAndSave));
        stopSaveBtn->setPosition({85.f, 65.f});
        menu->addChild(stopSaveBtn);

        // Row 2: Analyze | Watch | Pause | Leave
        auto analyzeSpr = ButtonSprite::create("Analyze", "goldFont.fnt", "GJ_button_02.png", 0.68f);
        auto analyzeBtn = CCMenuItemSpriteExtra::create(analyzeSpr, this, menu_selector(CounterMenuPopup::onAnalyze));
        analyzeBtn->setPosition({-130.f, 15.f});
        menu->addChild(analyzeBtn);

        auto watchSpr = ButtonSprite::create("Watch", "goldFont.fnt", "GJ_button_04.png", 0.68f);
        auto watchBtn = CCMenuItemSpriteExtra::create(watchSpr, this, menu_selector(CounterMenuPopup::onWatch));
        watchBtn->setPosition({-35.f, 15.f});
        menu->addChild(watchBtn);

        auto pauseSpr = ButtonSprite::create("Pause", "goldFont.fnt", "GJ_button_05.png", 0.65f);
        m_pauseAnalyzeBtn = CCMenuItemSpriteExtra::create(pauseSpr, this, menu_selector(CounterMenuPopup::onPauseAnalyze));
        m_pauseAnalyzeBtn->setPosition({55.f, 15.f});
        menu->addChild(m_pauseAnalyzeBtn);

        auto leaveSpr = ButtonSprite::create("Leave", "goldFont.fnt", "GJ_button_06.png", 0.65f);
        m_leaveAnalyzeBtn = CCMenuItemSpriteExtra::create(leaveSpr, this, menu_selector(CounterMenuPopup::onLeaveAnalyze));
        m_leaveAnalyzeBtn->setPosition({135.f, 15.f});
        menu->addChild(leaveAnalyzeBtn);

        // Row 3: Hitboxes | Frame Stepper | Bot Search
        auto hbSpr = ButtonSprite::create(
            CounterState::hitboxesEnabled ? "Hitboxes: ON" : "Hitboxes: OFF",
            "goldFont.fnt", "GJ_button_01.png", 0.58f
        );
        auto hbBtn = CCMenuItemSpriteExtra::create(hbSpr, this, menu_selector(CounterMenuPopup::onToggleHitboxes));
        hbBtn->setPosition({-125.f, -35.f});
        menu->addChild(hbBtn);

        auto fsSpr = ButtonSprite::create(
            CounterState::frameStepperEnabled ? "Stepper: ON" : "Stepper: OFF",
            "goldFont.fnt", "GJ_button_01.png", 0.58f
        );
        auto fsBtn = CCMenuItemSpriteExtra::create(fsSpr, this, menu_selector(CounterMenuPopup::onToggleStepper));
        fsBtn->setPosition({0.f, -35.f});
        menu->addChild(fsBtn);

        auto botSpr = ButtonSprite::create("Bot Search", "goldFont.fnt", "GJ_button_02.png", 0.62f);
        auto botBtn = CCMenuItemSpriteExtra::create(botSpr, this, menu_selector(CounterMenuPopup::onBotSearch));
        botBtn->setPosition({125.f, -35.f});
        menu->addChild(botBtn);

        m_statusLabel = CCLabelBMFont::create("", "chatFont.fnt");
        m_statusLabel->setScale(0.72f);
        m_statusLabel->setAlignment(kCCTextAlignmentCenter);
        m_statusLabel->setPosition({m_size.width / 2.f, 36.f});
        m_mainLayer->addChild(m_statusLabel);

        m_mainLayer->addChild(menu);
        refreshStatus();
        this->scheduleUpdate();
        return true;
    }

    void refreshStatus() {
        const auto& target = !CounterState::savedClicks.empty()
            ? CounterState::savedClicks
            : CounterState::currentClicks;

        if (CounterState::isAnalyzing && !target.empty()) {
            int pct = static_cast<int>((CounterState::analysisIndex * 100) / target.size());
            m_statusLabel->setString(
                fmt::format("Analyzing... {}% ({}/{})\nPress Pause or Leave to save progress",
                pct, CounterState::analysisIndex, target.size()).c_str()
            );
        } else if (CounterState::analysisIndex > 0 && CounterState::analysisIndex < target.size()) {
            int pct = static_cast<int>((CounterState::analysisIndex * 100) / target.size());
            m_statusLabel->setString(
                fmt::format("Saved Analysis Paused at {}% - Press Analyze to continue!", pct).c_str()
            );
        } else {
            m_statusLabel->setString(
                fmt::format("Saved Clicks: {} | Drag ADM icon in Pause Menu to move it",
                CounterState::savedClicks.size()).c_str()
            );
        }
    }

    void update(float dt) override {
        if (!CounterState::isAnalyzing || CounterState::analysisPaused) return;

        const auto& target = !CounterState::savedClicks.empty()
"version": "1.1.5",
