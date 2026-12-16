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
#include <filesystem>
#include <cmath>
#include <algorithm>
#include <cstdlib>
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
    float x;
    float y;
    double yVel;
    float rotation;
};

struct RowCounts {
    int r0_1 = 0, r1_2 = 0, r2_3 = 0, r3_4 = 0, r5_6 = 0, r7_9 = 0, r10_16 = 0;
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
            "0-1: {}\n1-2: {}\n2-3: {}\n3-4: {}\n5-6: {}\n7-9: {}\n10-16: {}",
            r0_1, r1_2, r2_3, r3_4, r5_6, r7_9, r10_16
        );
    }
};

namespace CounterState {
    CounterMode mode = CounterMode::None;
    std::vector<ClickAction> currentClicks;
    std::vector<ClickAction> savedClicks;
    size_t playbackIndex = 0;
    bool isReplayingInput = false;
    bool frameFixEnabled = true;
    bool loadedFromDisk = false;

    // Analysis state
    bool isAnalyzing = false;
    bool analysisPaused = false;
    size_t analysisIndex = 0;
    double analysisPrevFrame = -1.0;
    RowCounts savedAnalysisRows;

    // Mechanics & UI state
    bool hitboxesEnabled = false;
    bool frameStepperEnabled = false;
    bool stepOneFrameRequested = false;
    float admPosX = -1.f;
    float admPosY = -1.f;

    std::filesystem::path getMacrosDir() {
        std::filesystem::path dir = (Mod::get()->getSaveDir() / "macros").string();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir;
    }

        std::filesystem::path getMacrosDir() {
        if (const char* userProfile = std::getenv("USERPROFILE")) {
            std::filesystem::path localMacros = std::filesystem::path(userProfile) / "Downloads" / "framewindowcounter" / "macros";
            if (std::filesystem::exists(localMacros)) {
                return localMacros;
            }
        }
        std::filesystem::path dir = (Mod::get()->getSaveDir() / "macros").string();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir;
    }

        return name.empty() ? "macro" : name;
    }

    std::filesystem::path getMacroFilePath() {
        std::string levelName = "saved_macro";
        if (auto pl = PlayLayer::get(); pl && pl->m_level) {
            levelName = sanitizeFileName(pl->m_level->m_levelName);
        }
        return getMacrosDir() / (levelName + ".txt");
    }

    void saveRecordingToMacros() {
        auto path = getMacroFilePath();
        std::ofstream out(path.string());
        if (!out.is_open()) return;
        for (const auto& act : savedClicks) {
            out << fmt::format(
                "{} {:.2f} {} {:.4f} {:.4f} {:.6f} {:.4f}\n",
                act.tick, act.frame, act.down ? 1 : 0,
                act.x, act.y, act.yVel, act.rotation
            );
        }
    }

    void loadRecordingFromMacros() {
        admPosX = Mod::get()->getSavedValue<float>("adm-pos-x", -1.f);
        admPosY = Mod::get()->getSavedValue<float>("adm-pos-y", -1.f);

        auto path = getMacroFilePath();
        std::ifstream in(path.string());
        if (!in.is_open()) return;

        savedClicks.clear();
        int t = 0, d = 0;
        double f = 0.0, yv = 0.0;
        float px = 0.f, py = 0.f, rot = 0.f;
        while (in >> t >> f >> d >> px >> py >> yv >> rot) {
            savedClicks.push_back({t, f, d != 0, px, py, yv, rot});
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
        if (!Popup::init(410.f, 265.f)) return false;

        CounterState::loadRecordingFromMacros();
        this->setTitle("ADM Bot & Counter v1.1.5");

        auto menu = CCMenu::create();
        menu->setPosition({m_size.width / 2.f, m_size.height / 2.f});

        // Row 1: Record | Stop & Save | Open Macros
        auto recSpr = ButtonSprite::create("Record", "goldFont.fnt", "GJ_button_01.png", 0.65f);
        auto recBtn = CCMenuItemSpriteExtra::create(recSpr, this, menu_selector(CounterMenuPopup::onRecord));
        recBtn->setPosition({-130.f, 70.f});
        menu->addChild(recBtn);

        auto stopSaveSpr = ButtonSprite::create("Stop & Save", "goldFont.fnt", "GJ_button_06.png", 0.65f);
        auto stopSaveBtn = CCMenuItemSpriteExtra::create(stopSaveSpr, this, menu_selector(CounterMenuPopup::onStopAndSave));
        stopSaveBtn->setPosition({0.f, 70.f});
        menu->addChild(stopSaveBtn);

        auto folderSpr = ButtonSprite::create("Macros Folder", "goldFont.fnt", "GJ_button_04.png", 0.62f);
        auto folderBtn = CCMenuItemSpriteExtra::create(folderSpr, this, menu_selector(CounterMenuPopup::onOpenMacros));
        folderBtn->setPosition({130.f, 70.f});
        menu->addChild(folderBtn);

        // Row 2: Analyze | Watch | Pause | Leave
        auto analyzeSpr = ButtonSprite::create("Analyze", "goldFont.fnt", "GJ_button_02.png", 0.65f);
        auto analyzeBtn = CCMenuItemSpriteExtra::create(analyzeSpr, this, menu_selector(CounterMenuPopup::onAnalyze));
        analyzeBtn->setPosition({-135.f, 20.f});
        menu->addChild(analyzeBtn);

        auto watchSpr = ButtonSprite::create("Watch", "goldFont.fnt", "GJ_button_04.png", 0.65f);
        auto watchBtn = CCMenuItemSpriteExtra::create(watchSpr, this, menu_selector(CounterMenuPopup::onWatch));
        watchBtn->setPosition({-40.f, 20.f});
        menu->addChild(watchBtn);

        auto pauseSpr = ButtonSprite::create("Pause", "goldFont.fnt", "GJ_button_05.png", 0.62f);
        m_pauseAnalyzeBtn = CCMenuItemSpriteExtra::create(pauseSpr, this, menu_selector(CounterMenuPopup::onPauseAnalyze));
        m_pauseAnalyzeBtn->setPosition({50.f, 20.f});
        menu->addChild(m_pauseAnalyzeBtn);

        auto leaveSpr = ButtonSprite::create("Leave", "goldFont.fnt", "GJ_button_06.png", 0.62f);
        m_leaveAnalyzeBtn = CCMenuItemSpriteExtra::create(leaveSpr, this, menu_selector(CounterMenuPopup::onLeaveAnalyze));
        m_leaveAnalyzeBtn->setPosition({135.f, 20.f});
        menu->addChild(m_leaveAnalyzeBtn);

        // Row 3: Hitboxes | Stepper | Bot Search
        auto hbSpr = ButtonSprite::create(
            CounterState::hitboxesEnabled ? "Hitboxes: ON" : "Hitboxes: OFF",
            "goldFont.fnt", "GJ_button_01.png", 0.56f
        );
        auto hbBtn = CCMenuItemSpriteExtra::create(hbSpr, this, menu_selector(CounterMenuPopup::onToggleHitboxes));
        hbBtn->setPosition({-130.f, -30.f});
        menu->addChild(hbBtn);

        auto fsSpr = ButtonSprite::create(
            CounterState::frameStepperEnabled ? "Stepper: ON" : "Stepper: OFF",
            "goldFont.fnt", "GJ_button_01.png", 0.56f
        );
        auto fsBtn = CCMenuItemSpriteExtra::create(fsSpr, this, menu_selector(CounterMenuPopup::onToggleStepper));
        fsBtn->setPosition({0.f, -30.f});
        menu->addChild(fsBtn);

        auto botSpr = ButtonSprite::create("Bot Search", "goldFont.fnt", "GJ_button_02.png", 0.60f);
        auto botBtn = CCMenuItemSpriteExtra::create(botSpr, this, menu_selector(CounterMenuPopup::onBotSearch));
        botBtn->setPosition({130.f, -30.f});
        menu->addChild(botBtn);

        m_statusLabel = CCLabelBMFont::create("", "chatFont.fnt");
        m_statusLabel->setScale(0.70f);
        m_statusLabel->setAlignment(kCCTextAlignmentCenter);
        m_statusLabel->setPosition({m_size.width / 2.f, 38.f});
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

