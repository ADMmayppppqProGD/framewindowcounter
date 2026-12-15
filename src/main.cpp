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

using namespace geode::prelude;

enum class CounterMode {
    None,
    Record,
    Watch
};

struct ClickAction {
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
    std::vector<ClickAction> savedBeatenClicks;
    size_t playbackIndex = 0;
    bool loadedFromDisk = false;

    
            std::string getSavePath() {
        return (Mod::get()->getSaveDir() / "beaten_recording.txt").string();
    }

    void saveBeatenToDisk() {
        std::ofstream out(getSavePath());
        if (!out.is_open()) return;
        for (const auto& act : savedBeatenClicks) {
            out << fmt::format("{:.2f} {}\n", act.frame, act.down ? 1 : 0);
        }
    }


    void loadBeatenFromDisk() {
        if (loadedFromDisk) return;
        loadedFromDisk = true;

        std::ifstream in(getSavePath());
        if (!in.is_open()) return;

        savedBeatenClicks.clear();
        double f = 0.0;
        int d = 0;
        while (in >> f >> d) {
            savedBeatenClicks.push_back({f, d != 0});
        }
    }

    RowCounts computeRows(const std::vector<ClickAction>& clicks, size_t maxCount = std::string::npos) {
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
}

class CounterMenuPopup : public geode::Popup {
protected:
    bool init() override {
        if (!Popup::init(340.f, 200.f)) return false;

        CounterState::loadBeatenFromDisk();
        this->setTitle("ADM Frame Counter");

        auto menu = CCMenu::create();
        menu->setPosition({m_size.width / 2.f, m_size.height / 2.f - 10.f});

        auto recSpr = ButtonSprite::create("Record", "goldFont.fnt", "GJ_button_01.png", 0.8f);
        auto recBtn = CCMenuItemSpriteExtra::create(
            recSpr, this, menu_selector(CounterMenuPopup::onRecord)
        );
        recBtn->setPosition({-100.f, 25.f});
        menu->addChild(recBtn);

        auto analyzeSpr = ButtonSprite::create("Analyze", "goldFont.fnt", "GJ_button_02.png", 0.8f);
        auto analyzeBtn = CCMenuItemSpriteExtra::create(
            analyzeSpr, this, menu_selector(CounterMenuPopup::onAnalyze)
        );
        analyzeBtn->setPosition({0.f, 25.f});
        menu->addChild(analyzeBtn);

        auto watchSpr = ButtonSprite::create("Watch", "goldFont.fnt", "GJ_button_04.png", 0.8f);
        auto watchBtn = CCMenuItemSpriteExtra::create(
            watchSpr, this, menu_selector(CounterMenuPopup::onWatch)
        );
        watchBtn->setPosition({100.f, 25.f});
        menu->addChild(watchBtn);

        std::string status = fmt::format(
            "Saved Beaten Clicks: {}",
            CounterState::savedBeatenClicks.size()
        );
        auto statusLabel = CCLabelBMFont::create(status.c_str(), "chatFont.fnt");
        statusLabel->setScale(0.75f);
        statusLabel->setPosition({m_size.width / 2.f, 45.f});
        m_mainLayer->addChild(statusLabel);

        m_mainLayer->addChild(menu);
        return true;
    }

    void onRecord(CCObject*) {
        CounterState::mode = CounterMode::Record;
        CounterState::currentClicks.clear();
        CounterState::playbackIndex = 0;
        Notification::create("Recording started! Beat the level to save.", NotificationIcon::Info)->show();
        this->onClose(nullptr);
    }

    void onAnalyze(CCObject*) {
        CounterState::loadBeatenFromDisk();
        const auto& targetClicks = !CounterState::savedBeatenClicks.empty()
            ? CounterState::savedBeatenClicks
            : CounterState::currentClicks;

        if (targetClicks.empty()) {
            FLAlertLayer::create("Analyze", "No recorded clicks found yet.\nRecord and beat a level first!", "OK")->show();
            return;
        }

        auto counts = CounterState::computeRows(targetClicks);

        std::string details;
        size_t showLimit = std::min<size_t>(counts.deltas.size(), 12);
        for (size_t i = 0; i < showLimit; ++i) {
            details += fmt::format("{:.2f}f", counts.deltas[i]);
            if (i + 1 < showLimit) details += ", ";
        }
        if (counts.deltas.size() > showLimit) {
            details += "...";
        }

        std::string report = fmt::format(
            "{}\n\nFrames (0.01): {}",
            counts.formatRows(),
            details.empty() ? "0.00f" : details
        );

        FLAlertLayer::create("Frame Analysis", report, "OK")->show();
    }

    void onWatch(CCObject*) {
        CounterState::loadBeatenFromDisk();
        if (CounterState::savedBeatenClicks.empty() && CounterState::currentClicks.empty()) {
            FLAlertLayer::create("Watch", "No saved recording found.\nBeat a level while recording first!", "OK")->show();
            return;
        }

        if (CounterState::savedBeatenClicks.empty()) {
            CounterState::savedBeatenClicks = CounterState::currentClicks;
        }

        CounterState::mode = CounterMode::Watch;
        CounterState::playbackIndex = 0;

        if (auto playLayer = PlayLayer::get()) {
            playLayer->resetLevel();
        }

        Notification::create("Watch mode active!", NotificationIcon::Success)->show();
        this->onClose(nullptr);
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
        double m_totalFrames = 0.0;
        double m_lastClickFrame = 0.0;
        int m_clickCount = 0;
        CCLabelBMFont* m_counterLabel = nullptr;
    };

        bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        CounterState::loadBeatenFromDisk();
        m_fields->m_counterLabel = CCLabelBMFont::create("", "chatFont.fnt");
        m_fields->m_counterLabel->setAnchorPoint({0.f, 1.f});
        m_fields->m_counterLabel->setAlignment(kCCTextAlignmentLeft);
        m_fields->m_counterLabel->setPosition({12.f, CCDirector::sharedDirector()->getWinSize().height - 35.f});
        m_fields->m_counterLabel->setScale(0.65f);
        m_fields->m_counterLabel->setZOrder(999);
        this->addChild(m_fields->m_counterLabel);

        updateCounterDisplay();
        return true;
    }

    void updateCounterDisplay() {
        if (!m_fields->m_counterLabel) return;

        if (CounterState::mode == CounterMode::Watch) {
            auto counts = CounterState::computeRows(
                CounterState::savedBeatenClicks,
                CounterState::playbackIndex
            );
            std::string text = fmt::format(
                "[WATCH] Frame: {:.2f}\n{}",
                m_fields->m_totalFrames,
                counts.formatRows()
            );
            m_fields->m_counterLabel->setString(text.c_str());
        } else if (CounterState::mode == CounterMode::Record) {
            double delta = m_fields->m_totalFrames - m_fields->m_lastClickFrame;
            std::string text = fmt::format(
                "[REC] Click #{} | Frame: {:.2f} (+{:.2f}f)",
                m_fields->m_clickCount,
                m_fields->m_totalFrames,
                delta
            );
            m_fields->m_counterLabel->setString(text.c_str());
        } else {
            m_fields->m_counterLabel->setString("");
        }
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);

        m_fields->m_totalFrames += static_cast<double>(dt) * 240.0;

        if (CounterState::mode == CounterMode::Watch) {
            while (CounterState::playbackIndex < CounterState::savedBeatenClicks.size() &&
                   CounterState::savedBeatenClicks[CounterState::playbackIndex].frame <= m_fields->m_totalFrames) {
                auto action = CounterState::savedBeatenClicks[CounterState::playbackIndex];
                this->handleButton(action.down, 1, true);
                CounterState::playbackIndex++;
            }
            updateCounterDisplay();
        }
    }
    void resetLevel() {
        PlayLayer::resetLevel();
        m_fields->m_totalFrames = 0.0;
        m_fields->m_lastClickFrame = 0.0;
        m_fields->m_clickCount = 0;
        CounterState::playbackIndex = 0;

        if (CounterState::mode == CounterMode::Record) {
            CounterState::currentClicks.clear();
        }
        updateCounterDisplay();
    }

    void levelComplete() {
        PlayLayer::levelComplete();

        if (CounterState::mode == CounterMode::Record && !CounterState::currentClicks.empty()) {
            CounterState::savedBeatenClicks = CounterState::currentClicks;
            CounterState::saveBeatenToDisk();
            CounterState::mode = CounterMode::None;
            Notification::create("Level beaten! Recording saved.", NotificationIcon::Success)->show();
        }
    }

    void handleInputEvent(bool down) {
        double currentFrame = std::round(m_fields->m_totalFrames * 100.0) / 100.0;

        if (CounterState::mode == CounterMode::Record) {
            CounterState::currentClicks.push_back({currentFrame, down});
        }

        if (down) {
            m_fields->m_lastClickFrame = currentFrame;
            m_fields->m_clickCount++;
            updateCounterDisplay();
        }
    }
};

class $modify(MyGameLayer, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        GJBaseGameLayer::handleButton(down, button, isPlayer1);

        if (isPlayer1 && button == 1) {
            if (auto basePlay = typeinfo_cast<PlayLayer*>(this)) {
                static_cast<MyPlayLayer*>(basePlay)->handleInputEvent(down);
            }
        }
    }
};

class $modify(MyPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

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

        auto menu = CCMenu::createWithItem(btn);
        menu->setPosition({winSize.width - 42.f, winSize.height - 42.f});
        menu->setZOrder(999);
        this->addChild(menu);
    }

    void onOpenCounterMenu(CCObject*) {
        CounterMenuPopup::create()->show();
    }
};
