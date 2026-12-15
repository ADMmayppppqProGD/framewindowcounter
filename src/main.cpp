#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>

#include <vector>
#include <algorithm>

using namespace geode::prelude;

struct RecordedClick {
    int frame;
    bool down;
};

enum class CounterMode {
    Idle,
    Record,
    Watch
};

// Shared state across PlayLayer and the Popup Menu
namespace CounterState {
    CounterMode mode = CounterMode::Idle;
    std::vector<RecordedClick> recordedClicks;
    size_t playbackIndex = 0;
    int lastAnalyzedOffset = 0;
}

// Popup Menu for Record, Watch, and Analyze
class CounterMenuPopup : public geode::Popup {
protected:
    CCLabelBMFont* m_statusLabel = nullptr;
    CCLabelBMFont* m_statsLabel = nullptr;

    bool init() override {
    if (!Popup::init(320.f, 180.f)) return false;

        this->setTitle("Frame Window Counter");

        auto winSize = m_mainLayer->getContentSize();

        m_statusLabel = CCLabelBMFont::create("", "goldFont.fnt");
        m_statusLabel->setPosition({winSize.width / 2, winSize.height - 52.f});
        m_statusLabel->setScale(0.55f);
        m_mainLayer->addChild(m_statusLabel);

        m_statsLabel = CCLabelBMFont::create("", "chatFont.fnt");
        m_statsLabel->setPosition({winSize.width / 2, winSize.height / 2 + 5.f});
        m_statsLabel->setScale(0.75f);
        m_mainLayer->addChild(m_statsLabel);

        auto menu = CCMenu::create();
        menu->setPosition({winSize.width / 2, 42.f});
        m_mainLayer->addChild(menu);

        // Record Button
        auto recSpr = ButtonSprite::create("Record", "goldFont.fnt", "GJ_button_06.png", 0.7f);
        auto recBtn = CCMenuItemSpriteExtra::create(recSpr, this, menu_selector(CounterMenuPopup::onRecord));
        recBtn->setPosition({-95.f, 0.f});
        menu->addChild(recBtn);

        // Watch (Playback) Button
        auto watchSpr = ButtonSprite::create("Watch", "goldFont.fnt", "GJ_button_01.png", 0.7f);
        auto watchBtn = CCMenuItemSpriteExtra::create(watchSpr, this, menu_selector(CounterMenuPopup::onWatch));
        watchBtn->setPosition({0.f, 0.f});
        menu->addChild(watchBtn);

        // Analyze Button
        auto analyzeSpr = ButtonSprite::create("Analyze", "goldFont.fnt", "GJ_button_02.png", 0.7f);
        auto analyzeBtn = CCMenuItemSpriteExtra::create(analyzeSpr, this, menu_selector(CounterMenuPopup::onAnalyze));
        analyzeBtn->setPosition({95.f, 0.f});
        menu->addChild(analyzeBtn);

        this->refreshLabels();
        return true;
    }

    void refreshLabels() {
        const char* modeText = "Mode: Idle (Manual)";
        if (CounterState::mode == CounterMode::Record) modeText = "Mode: RECORDING";
        else if (CounterState::mode == CounterMode::Watch) modeText = "Mode: WATCHING (Playback)";

        m_statusLabel->setString(modeText);

        int totalPresses = 0;
        int tightestGap = 999999;
        int prevPressFrame = -1;

        for (const auto& click : CounterState::recordedClicks) {
            if (click.down) {
                totalPresses++;
                if (prevPressFrame != -1) {
                    int gap = click.frame - prevPressFrame;
                    if (gap < tightestGap) tightestGap = gap;
                }
                prevPressFrame = click.frame;
            }
        }

        std::string stats;
        if (totalPresses == 0) {
            stats = "No clicks recorded yet.\nSelect Record, then restart your attempt!";
        } else if (tightestGap == 999999) {
            stats = fmt::format("Recorded Clicks: {} | Need 2+ clicks for gap analysis", totalPresses);
        } else {
            stats = fmt::format(
                "Recorded Clicks: {} | Tightest Gap: {}f ({:.3f}s)",
                totalPresses,
                tightestGap,
                tightestGap / 240.0f
            );
        }
        m_statsLabel->setString(stats.c_str());
    }

    void onRecord(CCObject*) {
        if (CounterState::mode == CounterMode::Record) {
            CounterState::mode = CounterMode::Idle;
        } else {
            CounterState::recordedClicks.clear();
            CounterState::mode = CounterMode::Record;
            if (auto pl = PlayLayer::get()) {
                pl->resetLevel();
            }
        }
        this->refreshLabels();
    }

    void onWatch(CCObject*) {
        if (CounterState::recordedClicks.empty()) {
            FLAlertLayer::create("No Recording", "Record a run first before watching playback!", "OK")->show();
            return;
        }
        CounterState::mode = CounterMode::Watch;
        CounterState::playbackIndex = 0;
        if (auto pl = PlayLayer::get()) {
            pl->resetLevel();
        }
        this->refreshLabels();
    }

    void onAnalyze(CCObject*) {
        CounterState::mode = CounterMode::Idle;
        this->refreshLabels();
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
        CCLabelBMFont* m_counterLabel = nullptr;
        int m_totalFrames = 0;
        int m_lastClickFrame = 0;
        int m_clickCount = 0;
    };

    bool init(GJGameLevel* level, bool useReplay) {
        if (!PlayLayer::init(level, useReplay)) {
            return false;
        }

        float posX = static_cast<float>(Mod::get()->getSettingValue<double>("pos-x"));
        float posY = static_cast<float>(Mod::get()->getSettingValue<double>("pos-y"));
        float scale = static_cast<float>(Mod::get()->getSettingValue<double>("scale"));

        m_fields->m_counterLabel = CCLabelBMFont::create("Frame: 0 | Clicks: 0", "bigFont.fnt");
        m_fields->m_counterLabel->setPosition({posX, posY});
        m_fields->m_counterLabel->setAnchorPoint({0.5f, 0.5f});
        m_fields->m_counterLabel->setScale(scale);
        m_fields->m_counterLabel->setColor({100, 255, 100});
        m_fields->m_counterLabel->setOpacity(255);
        m_fields->m_counterLabel->setZOrder(9999);
        m_fields->m_counterLabel->setID("frame-counter-label"_spr);

        if (!Mod::get()->getSettingValue<bool>("enabled")) {
            m_fields->m_counterLabel->setVisible(false);
        }

        if (m_uiLayer) {
            m_uiLayer->addChild(m_fields->m_counterLabel, 9999);

            // Small on-screen Icon Button to open the menu anytime
            auto iconSpr = CCSprite::createWithSpriteFrameName("GJ_optionsBtn02_001.png");
            iconSpr->setScale(0.6f);
            auto iconBtn = CCMenuItemSpriteExtra::create(iconSpr, this, menu_selector(MyPlayLayer::onOpenCounterMenu));
            auto topMenu = CCMenu::createWithItem(iconBtn);
            topMenu->setPosition({545.f, 300.f});
            topMenu->setZOrder(9999);
            m_uiLayer->addChild(topMenu, 9999);
        } else {
            this->addChild(m_fields->m_counterLabel, 9999);
        }
GameManager::sharedState()->setGameVariable("0024", true);


        return true;
    }

    void onOpenCounterMenu(CCObject*) {
        CounterMenuPopup::create()->show();
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);

        // Execute recorded clicks automatically in Watch mode
        if (CounterState::mode == CounterMode::Watch) {
            while (CounterState::playbackIndex < CounterState::recordedClicks.size() &&
                   CounterState::recordedClicks[CounterState::playbackIndex].frame <= m_fields->m_totalFrames) {
                auto& action = CounterState::recordedClicks[CounterState::playbackIndex];
                this->handleButton(action.down, 1, true);
                CounterState::playbackIndex++;
            }
        }

        m_fields->m_totalFrames++;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        m_fields->m_totalFrames = 0;
        m_fields->m_lastClickFrame = 0;
        m_fields->m_clickCount = 0;
        CounterState::playbackIndex = 0;

        if (CounterState::mode == CounterMode::Record) {
            CounterState::recordedClicks.clear();
        }

        if (m_fields->m_counterLabel) {
            const char* prefix = (CounterState::mode == CounterMode::Record) ? "[REC] " :
                                 (CounterState::mode == CounterMode::Watch) ? "[WATCH] " : "";
            auto text = fmt::format("{}Frame: 0 | Clicks: 0", prefix);
            m_fields->m_counterLabel->setString(text.c_str());
        }
    }

    void handleInputEvent(bool down) {
        int currentFrame = m_fields->m_totalFrames;

        if (CounterState::mode == CounterMode::Record) {
            CounterState::recordedClicks.push_back({currentFrame, down});
        }

        if (down) {
            int delta = currentFrame - m_fields->m_lastClickFrame;
            m_fields->m_lastClickFrame = currentFrame;
            m_fields->m_clickCount++;

            if (m_fields->m_counterLabel) {
                const char* prefix = (CounterState::mode == CounterMode::Record) ? "[REC] " :
                                     (CounterState::mode == CounterMode::Watch) ? "[WATCH] " : "";
                auto text = fmt::format(
                    "{}Click #{} | Frame: {} (+{}f)",
                    prefix,
                    m_fields->m_clickCount,
                    currentFrame,
                    delta
                );
                m_fields->m_counterLabel->setString(text.c_str());
            }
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

// Also add the icon button inside the Pause Menu
class CounterMenuPopup;
// Also add the icon button inside the Pause Menu
class CounterMenuPopup;

class $modify(MyPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        auto winSize = CCDirector::sharedDirector()->getWinSize();
        auto spr = CCSprite::createWithSpriteFrameName("GJ_optionsBtn_001.png");
        spr->setScale(0.75f);

        auto btn = CCMenuItemSpriteExtra::create(
            spr,
            this,
            menu_selector(MyPauseLayer::onOpenCounterMenu)
        );

        auto menu = CCMenu::createWithItem(btn);
        menu->setPosition({winSize.width - 40.f, winSize.height - 40.f});
        menu->setZOrder(999);
        this->addChild(menu);
    }

    void onOpenCounterMenu(CCObject*) {
        CounterMenuPopup::create()->show();
    }
};
