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

    std::string sanitizeFileName(std::string name) {
        for (char& c : name) {
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') {
                c = '_';
            }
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
class NanGDAnalyzerHelper {
public:
    static std::string buildNanGDReport(const RowCounts& counts) {
        int total = int(counts.deltas.size());
        auto pct = [&](int count) -> double {
            return total > 0 ? (double(count) * 100.0) / double(total) : 0.0;
        };

        double sum = 0.0;
        for (double d : counts.deltas) sum += d;
        double avg = total > 0 ? (sum / double(total)) : 0.0;

        return fmt::format(
            "[NanGD Analysis v1.2.0 | 240Hz (1)]\n"
            "0-1f:   {} ({:.1f}%)\n"
            "1-2f:   {} ({:.1f}%)\n"
            "2-3f:   {} ({:.1f}%)\n"
            "3-4f:   {} ({:.1f}%)\n"
            "5-6f:   {} ({:.1f}%)\n"
            "7-9f:   {} ({:.1f}%)\n"
            "10-16f: {} ({:.1f}%)\n"
            "Total Inputs: {} | Avg Gap: {:.2f}f",
            counts.r0_1, pct(counts.r0_1),
            counts.r1_2, pct(counts.r1_2),
            counts.r2_3, pct(counts.r2_3),
            counts.r3_4, pct(counts.r3_4),
            counts.r5_6, pct(counts.r5_6),
            counts.r7_9, pct(counts.r7_9),
            counts.r10_16, pct(counts.r10_16),
            total, avg
        );
    }

    static CCNode* create240HzCircleBadge() {
        auto badge = CCNode::create();
        auto circle = CCDrawNode::create();
        circle->drawDot({0.f, 0.f}, 11.f, {0.15f, 0.85f, 0.25f, 0.95f});
        badge->addChild(circle);

        auto numLabel = CCLabelBMFont::create("1", "goldFont.fnt");
        numLabel->setScale(0.55f);
        numLabel->setPosition({0.f, 1.f});
        badge->addChild(numLabel);

        return badge;
    }
};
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

        if (CounterState::isAnalyzing && !target.empty()) {
            int pct = int((CounterState::analysisIndex * 100) / target.size());
            m_statusLabel->setString(
                fmt::format("Analyzing... {}% ({}/{})\nPress Pause or Leave to save progress",
                pct, CounterState::analysisIndex, target.size()).c_str()
            );
        } else if (CounterState::analysisIndex > 0 && CounterState::analysisIndex < target.size()) {
            int pct = int((CounterState::analysisIndex * 100) / target.size());
            m_statusLabel->setString(
                fmt::format("Saved Analysis Paused at {}% - Press Analyze to continue!", pct).c_str()
            );
        } else {
            m_statusLabel->setString(
                fmt::format("Input+Frame Fix Active | Macro Clicks: {}\nDrag ADM icon in Pause Menu to move it",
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
        std::string report = NanGDAnalyzerHelper::buildNanGDReport(CounterState::savedAnalysisRows);
        FLAlertLayer::create("NanGD Frame Analysis", report, "OK")->show();
    }
    }

    void onRecord(CCObject*) {
        CounterState::mode = CounterMode::Record;
        CounterState::currentClicks.clear();
        CounterState::playbackIndex = 0;
        Notification::create("Recording started (Input + Frame Fix)!", NotificationIcon::Info)->show();
        this->onClose(nullptr);
    }

    void onStopAndSave(CCObject*) {
        if (CounterState::currentClicks.empty() && CounterState::savedClicks.empty()) {
            FLAlertLayer::create("Stop & Save", "No clicks recorded yet!", "OK")->show();
            return;
        }
        if (!CounterState::currentClicks.empty()) {
            CounterState::savedClicks = CounterState::currentClicks;
            CounterState::saveRecordingToMacros();
        }
        CounterState::mode = CounterMode::None;
        CounterState::analysisIndex = 0;
        CounterState::analysisPrevFrame = -1.0;
        CounterState::savedAnalysisRows.reset();
        refreshStatus();
        Notification::create(
            fmt::format("Saved to macros folder ({} clicks)!", CounterState::savedClicks.size()),
            NotificationIcon::Success
        )->show();
    }

    void onOpenMacros(CCObject*) {
        auto dir = CounterState::getMacrosDir();
        file::openFolder(dir.string());
    }

    void onAnalyze(CCObject*) {
        CounterState::loadRecordingFromMacros();
        const auto& target = !CounterState::savedClicks.empty()
            ? CounterState::savedClicks
            : CounterState::currentClicks;

        if (target.empty()) {
            FLAlertLayer::create("Analyze", "No macro found in macros folder. Record first!", "OK")->show();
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
        Notification::create("Analysis paused & saved!", NotificationIcon::Info)->show();
    }

    void onLeaveAnalyze(CCObject*) {
        if (CounterState::isAnalyzing || CounterState::analysisIndex > 0) {
            CounterState::analysisPaused = true;
            CounterState::isAnalyzing = false;
            Notification::create("Left analysis - progress saved!", NotificationIcon::Info)->show();
        }
        this->onClose(nullptr);
    }

    void onWatch(CCObject*) {
        CounterState::loadRecordingFromMacros();
        if (CounterState::savedClicks.empty() && CounterState::currentClicks.empty()) {
            FLAlertLayer::create("Watch", "No saved macro found in macros folder!", "OK")->show();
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
        Notification::create("Watch active (Input + Frame Fix)!", NotificationIcon::Success)->show();
        this->onClose(nullptr);
    }

    void onToggleHitboxes(CCObject* sender) {
        CounterState::hitboxesEnabled = !CounterState::hitboxesEnabled;
        auto btn = static_cast<CCMenuItemSpriteExtra*>(sender);
        btn->setNormalImage(ButtonSprite::create(
            CounterState::hitboxesEnabled ? "Hitboxes: ON" : "Hitboxes: OFF",
            "goldFont.fnt", "GJ_button_01.png", 0.56f
        ));
    }

    void onToggleStepper(CCObject* sender) {
        CounterState::frameStepperEnabled = !CounterState::frameStepperEnabled;
        CounterState::stepOneFrameRequested = false;
        auto btn = static_cast<CCMenuItemSpriteExtra*>(sender);
        btn->setNormalImage(ButtonSprite::create(
            CounterState::frameStepperEnabled ? "Stepper: ON" : "Stepper: OFF",
            "goldFont.fnt", "GJ_button_01.png", 0.56f
        ));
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

        CounterState::loadRecordingFromMacros();
        auto winSize = CCDirector::sharedDirector()->getWinSize();

                m_fields->m_counterLabel = CCLabelBMFont::create("", "goldFont.fnt");
        m_fields->m_counterLabel->setAnchorPoint({0.f, 1.f});
        m_fields->m_counterLabel->setAlignment(kCCTextAlignmentLeft);
        m_fields->m_counterLabel->setPosition({34.f, winSize.height - 32.f});
        m_fields->m_counterLabel->setScale(0.55f);
        m_fields->m_counterLabel->setZOrder(999);
        this->addChild(m_fields->m_counterLabel);

        auto hzBadge = NanGDAnalyzerHelper::create240HzCircleBadge();
        hzBadge->setPosition({18.f, winSize.height - 40.f});
        hzBadge->setZOrder(999);
        this->addChild(hzBadge);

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
                "[WATCH - FrameFix] Frame: {:.2f}\n{}",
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
            int cpTick = m_fields->m_checkpointTicks.back();
            m_fields->m_physicsTick = cpTick;

            if (CounterState::mode == CounterMode::Record) {
                while (!CounterState::currentClicks.empty() &&
                       CounterState::currentClicks.back().tick > cpTick) {
                    CounterState::currentClicks.pop_back();
                }
                m_fields->m_clickCount = int(CounterState::currentClicks.size());
                m_fields->m_lastClickFrame = CounterState::currentClicks.empty()
                    ? 0.0
                    : CounterState::currentClicks.back().frame;
            }
        } else {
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
        PlayLayer::levelComplete();

        if (CounterState::mode == CounterMode::Record && !CounterState::currentClicks.empty()) {
            CounterState::savedClicks = CounterState::currentClicks;
            CounterState::saveRecordingToMacros();
            CounterState::mode = CounterMode::None;
            Notification::create("Level beaten! Saved to macros folder.", NotificationIcon::Success)->show();
        }
    }

    void onPhysicsTick() {
        if (CounterState::mode == CounterMode::Watch) {
            while (CounterState::playbackIndex < CounterState::savedClicks.size() &&
                   CounterState::savedClicks[CounterState::playbackIndex].tick <= m_fields->m_physicsTick) {
                const auto& action = CounterState::savedClicks[CounterState::playbackIndex];

                if (CounterState::frameFixEnabled && m_player1) {
                    m_player1->setPosition({action.x, action.y});
                    m_player1->m_yVelocity = action.yVel;
                    m_player1->setRotation(action.rotation);
                }

                CounterState::isReplayingInput = true;
                GJBaseGameLayer::handleButton(action.down, 1, true);
                CounterState::isReplayingInput = false;

                CounterState::playbackIndex++;
            }
            updateCounterDisplay();
        }
        m_fields->m_physicsTick++;
    }

    void handleInputEvent(bool down) {
        if (CounterState::isReplayingInput) return;

        double currentFrame = std::round((double(m_fields->m_physicsTick) / 4.0) * 100.0) / 100.0;

        if (CounterState::mode == CounterMode::Record && m_player1) {
            CounterState::currentClicks.push_back({
                m_fields->m_physicsTick,
                currentFrame,
                down,
                m_player1->getPositionX(),
                m_player1->getPositionY(),
                m_player1->m_yVelocity,
                m_player1->getRotation()
            });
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
        if (CounterState::mode == CounterMode::Watch && !CounterState::isReplayingInput) {
            return;
        }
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

        CounterState::loadRecordingFromMacros();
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

