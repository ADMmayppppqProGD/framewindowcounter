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

	bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
		if (!PlayLayer::init(level, useReplay, dontCreateObjects)) {
			return false;
		}

		auto winSize = CCDirector::sharedDirector()->getWinSize();

		m_fields->m_counterLabel = CCLabelBMFont::create("Frame: 0 | Clicks: 0", "bigFont.fnt");
		m_fields->m_counterLabel->setPosition({15.f, winSize.height - 25.f});
		m_fields->m_counterLabel->setAnchorPoint({0.f, 0.5f});
		m_fields->m_counterLabel->setScale(0.4f);
		m_fields->m_counterLabel->setOpacity(180);
		m_fields->m_counterLabel->setID("frame-counter-label"_spr);

		this->addChild(m_fields->m_counterLabel, 100);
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
			if (auto playLayer = typeinfo_cast<MyPlayLayer*>(this)) {
				playLayer->updateClickDisplay();
			}
		}
	}
};
