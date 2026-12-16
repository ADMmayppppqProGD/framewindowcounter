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

      std::string getSavePath() {
        return (Mod::get()->getSaveDir() / "adm_recording_v115.txt").string();
    }

    void saveRecordingToDisk() {
        std::ofstream out(getSavePath());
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

        std::ifstream in(getSavePath());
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
        menu->addChild(m_leaveAnalyzeBtn);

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
            ? CounterState::savedClicks
            : CounterState::currentClicks;

        if (target.empty()) {
            CounterState::isAnalyzing = false;
            return;
        }

        size_t stepEnd = std::min(target.size(), CounterState::analysisIndex + 2);
        for (; CounterState::analysisIndex < stepEnd; ++CounterState::analysisIndex) {
            const auto& act = target[CounterState::analysisIndex];
            if (act.down) {
                if (CounterState::analysisPrevFrame >= 0.0) {
                    CounterState::savedAnalysisRows.addDelta(act.frame - CounterState::analysisPrevFrame);
                } else {
                    CounterState::savedAnalysisRows.addDelta(act.frame);
                }
                CounterState::analysisPrevFrame = act.frame;
            }
        }

        refreshStatus();

        if (CounterState::analysisIndex >= target.size()) {
            CounterState::isAnalyzing = false;
            CounterState::analysisPaused = false;
            showFinalAnalysisReport();
            CounterState::analysisIndex = 0;
            CounterState::analysisPrevFrame = -1.0;
            CounterState::savedAnalysisRows.reset();
            refreshStatus();
        }
    }

    void showFinalAnalysisReport() {
        const auto& counts = CounterState::savedAnalysisRows;
        std::string details;
        size_t showLimit = std::min<size_t>(counts.deltas.size(), 12);
        for (size_t i = 0; i < showLimit; ++i) {
            details += fmt::format("{:.2f}f", counts.deltas[i]);
            if (i + 1 < showLimit) details += ", ";
        }
        if (counts.deltas.size() > showLimit) details += "...";

        std::string report = fmt::format(
            "{}\n\nFrames (0.01): {}",
            counts.formatRows(),
            details.empty() ? "0.00f" : details
        );
        FLAlertLayer::create("Analysis Complete", report, "OK")->show();
    }

    void onRecord(CCObject*) {
        CounterState::mode = CounterMode::Record;
        CounterState::currentClicks.clear();
        CounterState::playbackIndex = 0;
        Notification::create("Recording started! Beat level or press Stop & Save.", NotificationIcon::Info)->show();
        this->onClose(nullptr);
    }

    void onStopAndSave(CCObject*) {
        if (CounterState::currentClicks.empty() && CounterState::savedClicks.empty()) {
            FLAlertLayer::create("Stop & Save", "No clicks recorded yet!", "OK")->show();
            return;
        }
        if (!CounterState::currentClicks.empty()) {
            CounterState::savedClicks = CounterState::currentClicks;
            CounterState::saveRecordingToDisk();
        }
        CounterState::mode = CounterMode::None;
        CounterState::analysisIndex = 0;
        CounterState::analysisPrevFrame = -1.0;
        CounterState::savedAnalysisRows.reset();
        refreshStatus();
        Notification::create(
            fmt::format("Recording saved ({} clicks)!", CounterState::savedClicks.size()),
            NotificationIcon::Success
        )->show();
    }

    void onAnalyze(CCObject*) {
        CounterState::loadRecordingFromDisk();
        const auto& target = !CounterState::savedClicks.empty()
            ? CounterState::savedClicks
            : CounterState::currentClicks;

        if (target.empty()) {
            FLAlertLayer::create("Analyze", "No saved recording found. Record first!", "OK")->show();
            return;
        }

        if (CounterState::analysisIndex > 0 && CounterState::analysisIndex < target.size()) {
            CounterState::isAnalyzing = true;
            CounterState::analysisPaused = false;
            Notification::create("Resuming saved analysis...", NotificationIcon::Info)->show();
        } else {
            CounterState::analysisIndex = 0;
            CounterState::analysisPrevFrame = -1.0;
            CounterState::savedAnalysisRows.reset();
            CounterState::isAnalyzing = true;
            CounterState::analysisPaused = false;
        }
        refreshStatus();
    }

    void onPauseAnalyze(CCObject*) {
        if (!CounterState::isAnalyzing) {
            Notification::create("Nothing is currently analyzing.", NotificationIcon::Warning)->show();
            return;
        }
        CounterState::analysisPaused = true;
        CounterState::isAnalyzing = false;
        refreshStatus();
        Notification::create("Analysis paused & progress saved!", NotificationIcon::Info)->show();
    }

    void onLeaveAnalyze(CCObject*) {
        if (CounterState::isAnalyzing || CounterState::analysisIndex > 0) {
            CounterState::analysisPaused = true;
            CounterState::isAnalyzing = false;
            Notification::create("Left analysis - progress saved! Press Analyze to continue.", NotificationIcon::Info)->show();
        }
        this->onClose(nullptr);
    }

    void onWatch(CCObject*) {
        CounterState::loadRecordingFromDisk();
        if (CounterState::savedClicks.empty() && CounterState::currentClicks.empty()) {
            FLAlertLayer::create("Watch", "No saved recording found. Record & save first!", "OK")->show();
            return;
        }
        if (CounterState::savedClicks.empty()) {
            CounterState::savedClicks = CounterState::currentClicks;
        }

        CounterState::mode = CounterMode::Watch;
        CounterState::playbackIndex = 0;

        if (auto playLayer = PlayLayer::get()) {
            playLayer->resetLevel();
        }
        Notification::create("Watch mode active! Exact tick replay started.", NotificationIcon::Success)->show();
        this->onClose(nullptr);
    }

    void onToggleHitboxes(CCObject* sender) {
        CounterState::hitboxesEnabled = !CounterState::hitboxesEnabled;
        auto btn = static_cast<CCMenuItemSpriteExtra*>(sender);
        btn->setNormalImage(ButtonSprite::create(
            CounterState::hitboxesEnabled ? "Hitboxes: ON" : "Hitboxes: OFF",
            "goldFont.fnt", "GJ_button_01.png", 0.58f
        ));
    }

    void onToggleStepper(CCObject* sender) {
        CounterState::frameStepperEnabled = !CounterState::frameStepperEnabled;
        CounterState::stepOneFrameRequested = false;
        auto btn = static_cast<CCMenuItemSpriteExtra*>(sender);
        btn->setNormalImage(ButtonSprite::create(
            CounterState::frameStepperEnabled ? "Stepper: ON" : "Stepper: OFF",
            "goldFont.fnt", "GJ_button_01.png", 0.58f
        ));
        Notification::create(
            CounterState::frameStepperEnabled ? "Frame Stepper ON (Press Step button in-game)" : "Frame Stepper OFF",
            NotificationIcon::Info
        )->show();
    }

    void onBotSearch(CCObject*) {
        auto detected = CounterState::detectBotMods();
        std::string result;
        if (detected.empty()) {
            result = "Clean! None of xdBot, Eclipse, Silicate, GDH, or Jadelite were detected.";
        } else {
            result = "Bot / Cheat Mods Detected:\n";
            for (const auto& name : detected) {
                result += fmt::format("- {}\n", name);
            }
        }
        FLAlertLayer::create("Bot Search Scanner", result, "OK")->show();
    }

public:
    static CounterMenuPopup* create() {
        auto ret = new CounterMenuPopup();
        if (ret && ret->init()) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
};

class $modify(MyPlayLayer, PlayLayer) {
        struct Fields {
        int m_physicsTick = 0;
        double m_lastClickFrame = 0.0;
        int m_clickCount = 0;
        CCLabelBMFont* m_counterLabel = nullptr;
        CCDrawNode* m_hitboxDraw = nullptr;
        CCMenu* m_stepperMenu = nullptr;
        std::vector<int> m_checkpointTicks;
    };

    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;

        CounterState::loadRecordingFromDisk();

        auto winSize = CCDirector::sharedDirector()->getWinSize();

        m_fields->m_counterLabel = CCLabelBMFont::create("", "chatFont.fnt");
        m_fields->m_counterLabel->setAnchorPoint({0.f, 1.f});
        m_fields->m_counterLabel->setAlignment(kCCTextAlignmentLeft);
        m_fields->m_counterLabel->setPosition({12.f, winSize.height - 35.f});
        m_fields->m_counterLabel->setScale(0.65f);
        m_fields->m_counterLabel->setZOrder(999);
        this->addChild(m_fields->m_counterLabel);

        m_fields->m_hitboxDraw = CCDrawNode::create();
        m_fields->m_hitboxDraw->setZOrder(998);
        if (m_objectLayer) {
            m_objectLayer->addChild(m_fields->m_hitboxDraw);
        }

        auto stepSpr = ButtonSprite::create("Step +1f", "goldFont.fnt", "GJ_button_01.png", 0.6f);
        auto stepBtn = CCMenuItemSpriteExtra::create(stepSpr, this, menu_selector(MyPlayLayer::onStepFrame));
        m_fields->m_stepperMenu = CCMenu::createWithItem(stepBtn);
        m_fields->m_stepperMenu->setPosition({winSize.width - 55.f, 35.f});
        m_fields->m_stepperMenu->setZOrder(1000);
        m_fields->m_stepperMenu->setVisible(CounterState::frameStepperEnabled);
        this->addChild(m_fields->m_stepperMenu);

        updateCounterDisplay();
        return true;
    }

    void onStepFrame(CCObject*) {
        CounterState::stepOneFrameRequested = true;
    }

    void updateHitboxBorders() {
        if (!m_fields->m_hitboxDraw) return;
        m_fields->m_hitboxDraw->clear();

        if (!CounterState::hitboxesEnabled || !m_player1) return;

        auto drawBox = [&](CCRect rect, ccColor4F color) {
            CCPoint verts[4] = {
                {rect.getMinX(), rect.getMinY()},
                {rect.getMinX(), rect.getMaxY()},
                {rect.getMaxX(), rect.getMaxY()},
                {rect.getMaxX(), rect.getMinY()}
            };
            m_fields->m_hitboxDraw->drawPolygon(verts, 4, {0.f, 0.f, 0.f, 0.f}, 1.2f, color);
        };

        drawBox(m_player1->getObjectRect(), {0.f, 1.f, 0.f, 1.f});
        if (m_player2 && m_gameState.m_isDualMode) {
            drawBox(m_player2->getObjectRect(), {0.f, 0.8f, 1.f, 1.f});
        }

        if (m_sections.empty()) return;
        CCPoint pPos = m_player1->getPosition();
        CCArrayExt<GameObject*> objects(m_objects);
        for (auto* obj : objects) {
            if (!obj || std::abs(obj->getPositionX() - pPos.x) > 300.f) continue;
            if (obj->m_objectType == GameObjectType::Hazard || obj->m_objectType == GameObjectType::AnimatedHazard) {
                drawBox(obj->getObjectRect(), {1.f, 0.15f, 0.15f, 0.95f});
            } else if (obj->m_objectType == GameObjectType::Solid) {
                drawBox(obj->getObjectRect(), {0.2f, 0.5f, 1.f, 0.85f});
            }
        }
    }

    void updateCounterDisplay() {
        if (!m_fields->m_counterLabel) return;

        double currentFrame = std::round((double(m_fields->m_physicsTick) / 4.0) * 100.0) / 100.0;

        if (CounterState::mode == CounterMode::Watch) {
            auto counts = CounterState::computeRowsUpTo(
                CounterState::savedClicks,
                CounterState::playbackIndex
            );
            std::string text = fmt::format(
                "[WATCH] Frame: {:.2f}\n{}",
                currentFrame,
                counts.formatRows()
            );
            m_fields->m_counterLabel->setString(text.c_str());
        } else if (CounterState::mode == CounterMode::Record) {
            double delta = currentFrame - m_fields->m_lastClickFrame;
            std::string text = fmt::format(
                "[REC] Click #{} | Frame: {:.2f} (+{:.2f}f)",
                m_fields->m_clickCount,
                currentFrame,
                delta
            );
            m_fields->m_counterLabel->setString(text.c_str());
        } else {
            m_fields->m_counterLabel->setString("");
        }
    }

    void postUpdate(float dt) {
        if (m_fields->m_stepperMenu) {
            m_fields->m_stepperMenu->setVisible(CounterState::frameStepperEnabled);
        }

        if (CounterState::frameStepperEnabled) {
            if (!CounterState::stepOneFrameRequested) {
                updateHitboxBorders();
                return;
            }
            CounterState::stepOneFrameRequested = false;
            dt = 1.f / 60.f;
        }

        PlayLayer::postUpdate(dt);
        updateHitboxBorders();
    }

        void storeCheckpoint(CheckpointObject* cp) {
        PlayLayer::storeCheckpoint(cp);
        m_fields->m_checkpointTicks.push_back(m_fields->m_physicsTick);
    }

    void removeCheckpoint(bool first) {
        PlayLayer::removeCheckpoint(first);
        if (!m_fields->m_checkpointTicks.empty()) {
            if (first) {
                m_fields->m_checkpointTicks.erase(m_fields->m_checkpointTicks.begin());
            } else {
                m_fields->m_checkpointTicks.pop_back();
            }
        }
    }

    void resetLevel() {
        PlayLayer::resetLevel();

        if (m_isPracticeMode && !m_fields->m_checkpointTicks.empty()) {
            // Rewind to the last checkpoint tick instead of wiping all clicks!
            int cpTick = m_fields->m_checkpointTicks.back();
            m_fields->m_physicsTick = cpTick;

            if (CounterState::mode == CounterMode::Record) {
                while (!CounterState::currentClicks.empty() &&
                       CounterState::currentClicks.back().tick > cpTick) {
                    CounterState::currentClicks.pop_back();
                }
                m_fields->m_clickCount = static_cast<int>(CounterState::currentClicks.size());
                m_fields->m_lastClickFrame = CounterState::currentClicks.empty()
                    ? 0.0
                    : CounterState::currentClicks.back().frame;
            }
        } else {
            // Full restart from 0%
            m_fields->m_physicsTick = 0;
            m_fields->m_lastClickFrame = 0.0;
            m_fields->m_clickCount = 0;
            m_fields->m_checkpointTicks.clear();
            CounterState::playbackIndex = 0;

                        if (CounterState::mode == CounterMode::Record) {
                CounterState::currentClicks.clear();
            }
        }
        updateCounterDisplay();
    }

    void levelComplete() {
        if (CounterState::mode == CounterMode::Record && !CounterState::currentClicks.empty()) {
            PlayLayer::levelComplete();
            CounterState::savedClicks = CounterState::currentClicks;
            CounterState::saveRecordingToDisk();
            CounterState::mode = CounterMode::None;
            Notification::create("Level beaten! Recording saved automatically.", NotificationIcon::Success)->show();
        }
    }

    void onPhysicsTick() {
        if (CounterState::mode == CounterMode::Watch) {
            while (CounterState::playbackIndex < CounterState::savedClicks.size() &&
                   CounterState::savedClicks[CounterState::playbackIndex].tick <= m_fields->m_physicsTick) {
                const auto& action = CounterState::savedClicks[CounterState::playbackIndex];
                this->handleButton(action.down, 1, true);
                CounterState::playbackIndex++;
            }
            updateCounterDisplay();
        }
        m_fields->m_physicsTick++;
    }

    void handleInputEvent(bool down) {
        double currentFrame = std::round((double(m_fields->m_physicsTick) / 4.0) * 100.0) / 100.0;

        if (CounterState::mode == CounterMode::Record) {
            CounterState::currentClicks.push_back({m_fields->m_physicsTick, currentFrame, down});
        }

        if (down) {
            m_fields->m_lastClickFrame = currentFrame;
            m_fields->m_clickCount++;
            updateCounterDisplay();
        }
    }
};

class $modify(MyGameLayer, GJBaseGameLayer) {
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        if (auto basePlay = typeinfo_cast<PlayLayer*>(this)) {
            static_cast<MyPlayLayer*>(basePlay)->onPhysicsTick();
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        GJBaseGameLayer::handleButton(down, button, isPlayer1);

        if (isPlayer1 && button == 1) {
            if (auto basePlay = typeinfo_cast<PlayLayer*>(this)) {
                static_cast<MyPlayLayer*>(basePlay)->handleInputEvent(down);
            }
        }
    }
};

class DraggableADMMenu : public CCMenu {
public:
    bool m_isDragging = false;
    CCPoint m_touchStart;
    CCPoint m_menuStart;

    static DraggableADMMenu* createWithItem(CCMenuItem* item) {
        auto ret = new DraggableADMMenu();
        if (ret && ret->initWithArray(CCArray::createWithObject(item))) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        m_touchStart = touch->getLocation();
        m_menuStart = this->getPosition();
        m_isDragging = false;
        return CCMenu::ccTouchBegan(touch, event);
    }

    void ccTouchMoved(CCTouch* touch, CCEvent* event) override {
        CCPoint delta = touch->getLocation() - m_touchStart;
        if (delta.getLength() > 6.f) {
            m_isDragging = true;
            CCPoint newPos = m_menuStart + delta;
            this->setPosition(newPos);
            CounterState::admPosX = newPos.x;
            CounterState::admPosY = newPos.y;
        }
        if (!m_isDragging) {
            CCMenu::ccTouchMoved(touch, event);
        }
    }

    void ccTouchEnded(CCTouch* touch, CCEvent* event) override {
        if (m_isDragging) {
            Mod::get()->setSavedValue("adm-pos-x", CounterState::admPosX);
            Mod::get()->setSavedValue("adm-pos-y", CounterState::admPosY);
            m_pSelectedItem = nullptr;
            m_eState = kCCMenuStateWaiting;
        } else {
            CCMenu::ccTouchEnded(touch, event);
        }
    }
};

class $modify(MyPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        CounterState::loadRecordingFromDisk();
        auto winSize = CCDirector::sharedDirector()->getWinSize();

        auto admLabel = CCLabelBMFont::create("ADM", "bigFont.fnt");
        admLabel->setScale(0.42f);
        auto spr = CircleButtonSprite::create(
            admLabel,
            CircleBaseColor::Green,
            CircleBaseSize::Medium
        );
        spr->setScale(0.8f);

        auto btn = CCMenuItemSpriteExtra::create(
            spr,
            this,
            menu_selector(MyPauseLayer::onOpenCounterMenu)
        );

        auto menu = DraggableADMMenu::createWithItem(btn);
        float startX = (CounterState::admPosX >= 0.f) ? CounterState::admPosX : (winSize.width - 42.f);
        float startY = (CounterState::admPosY >= 0.f) ? CounterState::admPosY : (winSize.height - 110.f);
        menu->setPosition({startX, startY});
        menu->setZOrder(999);
        this->addChild(menu);
    }

    void onOpenCounterMenu(CCObject*) {
        CounterMenuPopup::create()->show();
    }
};

