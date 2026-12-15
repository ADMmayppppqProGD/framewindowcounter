#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>

using namespace geode::prelude;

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

        if (!Mod::get()->getSettingValue<bool>("enabled")) {
            return true;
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

        if (m_uiLayer) {
            m_uiLayer->addChild(m_fields->m_counterLabel, 9999);
        } else {
            this->addChild(m_fields->m_counterLabel, 9999);
        }

        return true;
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        m_fields->m_totalFrames++;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        m_fields->m_totalFrames = 0;
        m_fields->m_lastClickFrame = 0;
        m_fields->m_clickCount = 0;
        if (m_fields->m_counterLabel) {
            m_fields->m_counterLabel->setString("Frame: 0 | Clicks: 0");
        }
    }

    void updateClickDisplay() {
        int currentFrame = m_fields->m_totalFrames;
        int delta = currentFrame - m_fields->m_lastClickFrame;
        m_fields->m_lastClickFrame = currentFrame;
        m_fields->m_clickCount++;

        if (m_fields->m_counterLabel) {
            auto text = fmt::format(
                "Click #{} | Frame: {} (+{}f)",
                m_fields->m_clickCount,
                currentFrame,
                delta
            );
            m_fields->m_counterLabel->setString(text.c_str());
        }
    }
};

class $modify(MyGameLayer, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        GJBaseGameLayer::handleButton(down, button, isPlayer1);

        if (down && isPlayer1) {
            if (auto basePlay = typeinfo_cast<PlayLayer*>(this)) {
                static_cast<MyPlayLayer*>(basePlay)->updateClickDisplay();
            }
        }
    }
};
