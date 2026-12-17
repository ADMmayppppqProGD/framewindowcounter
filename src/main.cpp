#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/ui/TextInput.hpp>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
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

enum class MenuTab {
    Main,
    PracticeTools,
    Rows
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

struct CustomRowDef {
    std::string label;
    double minFrame;
    double maxFrame;
    int count = 0;
};

struct AnalysisSummary {
    std::vector<CustomRowDef> rows;
    std::vector<double> clickDeltas;
    std::vector<double> releaseDeltas;
    int totalPresses = 0;
    int totalReleases = 0;

    void resetCounts() {
        for (auto& r : rows) r.count = 0;
        clickDeltas.clear();
        releaseDeltas.clear();
        totalPresses = 0;
        totalReleases = 0;
    }

    void addDelta(double d, bool isPress) {
        double rounded = std::round(d * 100.0) / 100.0;
        if (isPress) {
            totalPresses++;
            clickDeltas.push_back(rounded);
        } else {
            totalReleases++;
            releaseDeltas.push_back(rounded);
        }

        for (auto& r : rows) {
            if (rounded >= r.minFrame && rounded <= r.maxFrame) {
                r.count++;
            }
        }
    }

    std::string formatRows() const {
        std::string out;
        for (size_t i = 0; i < rows.size(); ++i) {
            out += fmt::format("{}: {}", rows[i].label, rows[i].count);
            if (i + 1 < rows.size()) out += "\n";
        }
        return out;
    }
};

namespace CounterState {
    CounterMode mode = CounterMode::None;
    MenuTab activeTab = MenuTab::Main;
    std::vector<ClickAction> currentClicks;
    std::vector<ClickAction> savedClicks;
    size_t playbackIndex = 0;
    bool isReplayingInput = false;
    bool frameFixEnabled = true;
    bool settingsLoaded = false;

    // Custom Rows (Jade Counter style, max limit 10000)
    std::vector<CustomRowDef> rowDefs = {
        {"0-1", 0.0, 1.0, 0},
        {"1-2", 1.01, 2.0, 0},
        {"2-3", 2.01, 3.0, 0},
        {"3-4", 3.01, 4.0, 0},
        {"5-6", 5.0, 6.0, 0},
        {"7-9", 7.0, 9.0, 0},
        {"10-16", 10.0, 16.0, 0},
        {"17+", 17.0, 10000.0, 0}
    };

    // Analysis state (Pause, Leave, Resume)
    bool isAnalyzing = false;
    bool analysisPaused = false;
    size_t analysisIndex = 0;
    double analysisPrevPressFrame = -1.0;
    double analysisPrevReleaseFrame = -1.0;
    AnalysisSummary savedAnalysis;

    // Practice Tools tab toggles
    bool hitboxesEnabled = false;
    bool hitbordersEnabled = false;
    bool frameStepperEnabled = false;
    bool stepOneFrameRequested = false;

    // Draggable ADM button position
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

    void saveRowDefs() {
        std::string serialized;
        for (size_t i = 0; i < rowDefs.size(); ++i) {
            serialized += fmt::format("{}:{:.2f}:{:.2f};", rowDefs[i].label, rowDefs[i].minFrame, rowDefs[i].maxFrame);
        }
        Mod::get()->setSavedValue("custom-rows-v120", serialized);
    }

    void loadRowDefs() {
        std::string serialized = Mod::get()->getSavedValue<std::string>("custom-rows-v120", "");
        if (serialized.empty()) return;

        std::vector<CustomRowDef> parsed;
        std::stringstream ss(serialized);
        std::string item;
        while (std::getline(ss, item, ';')) {
            if (item.empty()) continue;
            size_t p1 = item.find(':');
            size_t p2 = item.find(':', p1 + 1);
            if (p1 != std::string::npos && p2 != std::string::npos) {
                std::string lbl = item.substr(0, p1);
                double mn = std::clamp(std::atof(item.substr(p1 + 1, p2 - p1 - 1).c_str()), 0.0, 10000.0);
                double mx = std::clamp(std::atof(item.substr(p2 + 1).c_str()), 0.0, 10000.0);
                if (mx < mn) std::swap(mn, mx);
                parsed.push_back({lbl, mn, mx, 0});
            }
        }
        if (!parsed.empty()) {
            rowDefs = parsed;
        }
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

    void loadSettingsAndMacros() {
        if (!settingsLoaded) {
            settingsLoaded = true;
            admPosX = Mod::get()->getSavedValue<float>("adm-pos-x", -1.f);
            admPosY = Mod::get()->getSavedValue<float>("adm-pos-y", -1.f);
            loadRowDefs();
        }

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

    AnalysisSummary computeSummaryUpTo(const std::vector<ClickAction>& clicks, size_t maxCount) {
        AnalysisSummary summary;
        summary.rows = rowDefs;
        summary.resetCounts();

        double prevPressFrame = -1.0;
        double prevReleaseFrame = -1.0;
        size_t limit = std::min(clicks.size(), maxCount);

        for (size_t i = 0; i < limit; ++i) {
            if (clicks[i].down) {
                double gap = (prevPressFrame >= 0.0) ? (clicks[i].frame - prevPressFrame) : clicks[i].frame;
                summary.addDelta(gap, true);
                prevPressFrame = clicks[i].frame;
            } else {
                double gap = (prevReleaseFrame >= 0.0) ? (clicks[i].frame - prevReleaseFrame) : clicks[i].frame;
                summary.addDelta(gap, false);
                prevReleaseFrame = clicks[i].frame;
            }
        }
        return summary;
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

class NanGDAnalyzerHelper {
public:
    static std::string buildNanGDReport(const AnalysisSummary& summary) {
        int totalInputs = summary.totalPresses + summary.totalReleases;
        auto pct = [&](int count) -> double {
            return totalInputs > 0 ? (double(count) * 100.0) / double(totalInputs) : 0.0;
        };

        std::string rowLines;
        for (const auto& r : summary.rows) {
            rowLines += fmt::format("{}: {} ({:.1f}%)\n", r.label, r.count, pct(r.count));
        }

        return fmt::format(
            "[NanGD Analysis v1.2.0 | 240Hz (1)]\n"
            "{}"
            "Clicks: {} | Releases: {} | Total: {}",
            rowLines,
            summary.totalPresses,
            summary.totalReleases,
            totalInputs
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
class CounterMenuPopup : public geode::Popup {
protected:
    CCNode* m_tabContainer = nullptr;
    CCLabelBMFont* m_statusLabel = nullptr;
    TextInput* m_minInput = nullptr;
    TextInput* m_maxInput = nullptr;
    TextInput* m_editIdxInput = nullptr;

    bool init() override {
        if (!Popup::init(430.f, 285.f)) return false;

        CounterState::loadSettingsAndMacros();
        this->setTitle("ADM Counter v1.2.0 (240Hz)");

        m_tabContainer = CCNode::create();
        m_tabContainer->setPosition({0.f, 0.f});
        m_mainLayer->addChild(m_tabContainer);

        m_statusLabel = CCLabelBMFont::create("", "chatFont.fnt");
        m_statusLabel->setScale(0.68f);
        m_statusLabel->setAlignment(kCCTextAlignmentCenter);
        m_statusLabel->setPosition({m_size.width / 2.f, 26.f});
        m_mainLayer->addChild(m_statusLabel);

        rebuildTabUI();
        this->scheduleUpdate();
        return true;
    }

    void rebuildTabUI() {
        m_tabContainer->removeAllChildren();
        m_minInput = nullptr;
        m_maxInput = nullptr;
        m_editIdxInput = nullptr;

        auto menu = CCMenu::create();
        menu->setPosition({m_size.width / 2.f, m_size.height / 2.f});
        m_tabContainer->addChild(menu);

        // Top Navigation Tabs: Main | Practice Tools | Rows
        auto tabMainSpr = ButtonSprite::create(
            "Main", "goldFont.fnt",
            CounterState::activeTab == MenuTab::Main ? "GJ_button_01.png" : "GJ_button_04.png", 0.6f
        );
        auto tabMainBtn = CCMenuItemSpriteExtra::create(tabMainSpr, this, menu_selector(CounterMenuPopup::onTabMain));
        tabMainBtn->setPosition({-130.f, 92.f});
        menu->addChild(tabMainBtn);

        auto tabPracSpr = ButtonSprite::create(
            "Practice Tools", "goldFont.fnt",
            CounterState::activeTab == MenuTab::PracticeTools ? "GJ_button_01.png" : "GJ_button_04.png", 0.56f
        );
        auto tabPracBtn = CCMenuItemSpriteExtra::create(tabPracSpr, this, menu_selector(CounterMenuPopup::onTabPractice));
        tabPracBtn->setPosition({0.f, 92.f});
        menu->addChild(tabPracBtn);

        auto tabRowsSpr = ButtonSprite::create(
            "Rows", "goldFont.fnt",
            CounterState::activeTab == MenuTab::Rows ? "GJ_button_01.png" : "GJ_button_04.png", 0.6f
        );
        auto tabRowsBtn = CCMenuItemSpriteExtra::create(tabRowsSpr, this, menu_selector(CounterMenuPopup::onTabRows));
        tabRowsBtn->setPosition({130.f, 92.f});
        menu->addChild(tabRowsBtn);

        if (CounterState::activeTab == MenuTab::Main) {
            // Row 1: Record | Stop & Save | Macros Folder
            auto recSpr = ButtonSprite::create("Record", "goldFont.fnt", "GJ_button_01.png", 0.64f);
            auto recBtn = CCMenuItemSpriteExtra::create(recSpr, this, menu_selector(CounterMenuPopup::onRecord));
            recBtn->setPosition({-135.f, 35.f});
            menu->addChild(recBtn);

            auto stopSaveSpr = ButtonSprite::create("Stop & Save", "goldFont.fnt", "GJ_button_06.png", 0.64f);
            auto stopSaveBtn = CCMenuItemSpriteExtra::create(stopSaveSpr, this, menu_selector(CounterMenuPopup::onStopAndSave));
            stopSaveBtn->setPosition({0.f, 35.f});
            menu->addChild(stopSaveBtn);

            auto folderSpr = ButtonSprite::create("Macros Folder", "goldFont.fnt", "GJ_button_04.png", 0.60f);
            auto folderBtn = CCMenuItemSpriteExtra::create(folderSpr, this, menu_selector(CounterMenuPopup::onOpenMacros));
            folderBtn->setPosition({135.f, 35.f});
            menu->addChild(folderBtn);

            // Row 2: Analyze | Watch | Pause | Leave
            auto analyzeSpr = ButtonSprite::create("Analyze", "goldFont.fnt", "GJ_button_02.png", 0.64f);
            auto analyzeBtn = CCMenuItemSpriteExtra::create(analyzeSpr, this, menu_selector(CounterMenuPopup::onAnalyze));
            analyzeBtn->setPosition({-140.f, -20.f});
            menu->addChild(analyzeBtn);

            auto watchSpr = ButtonSprite::create("Watch", "goldFont.fnt", "GJ_button_04.png", 0.64f);
            auto watchBtn = CCMenuItemSpriteExtra::create(watchSpr, this, menu_selector(CounterMenuPopup::onWatch));
            watchBtn->setPosition({-45.f, -20.f});
            menu->addChild(watchBtn);

            auto pauseSpr = ButtonSprite::create("Pause", "goldFont.fnt", "GJ_button_05.png", 0.62f);
            auto pauseBtn = CCMenuItemSpriteExtra::create(pauseSpr, this, menu_selector(CounterMenuPopup::onPauseAnalyze));
            pauseBtn->setPosition({48.f, -20.f});
            menu->addChild(pauseBtn);

            auto leaveSpr = ButtonSprite::create("Leave", "goldFont.fnt", "GJ_button_06.png", 0.62f);
            auto leaveBtn = CCMenuItemSpriteExtra::create(leaveSpr, this, menu_selector(CounterMenuPopup::onLeaveAnalyze));
            leaveBtn->setPosition({138.f, -20.f});
            menu->addChild(leaveBtn);

            // Row 3: Bot Search
            auto botSpr = ButtonSprite::create("Bot Search (xdBot / Eclipse / GDH)", "goldFont.fnt", "GJ_button_02.png", 0.56f);
            auto botBtn = CCMenuItemSpriteExtra::create(botSpr, this, menu_selector(CounterMenuPopup::onBotSearch));
            botBtn->setPosition({0.f, -72.f});
            menu->addChild(botBtn);

        } else if (CounterState::activeTab == MenuTab::PracticeTools) {
            // Practice Tools Tab: Hitboxes | Hitborders | Frame Stepper
            auto hbSpr = ButtonSprite::create(
                CounterState::hitboxesEnabled ? "Hitboxes: ON" : "Hitboxes: OFF",
                "goldFont.fnt", CounterState::hitboxesEnabled ? "GJ_button_01.png" : "GJ_button_06.png", 0.66f
            );
            auto hbBtn = CCMenuItemSpriteExtra::create(hbSpr, this, menu_selector(CounterMenuPopup::onToggleHitboxes));
            hbBtn->setPosition({-105.f, 25.f});
            menu->addChild(hbBtn);

            auto hbordSpr = ButtonSprite::create(
                CounterState::hitbordersEnabled ? "Hitborders: ON" : "Hitborders: OFF",
                "goldFont.fnt", CounterState::hitbordersEnabled ? "GJ_button_01.png" : "GJ_button_06.png", 0.66f
            );
            auto hbordBtn = CCMenuItemSpriteExtra::create(hbordSpr, this, menu_selector(CounterMenuPopup::onToggleHitborders));
            hbordBtn->setPosition({105.f, 25.f});
            menu->addChild(hbordBtn);

            auto fsSpr = ButtonSprite::create(
                CounterState::frameStepperEnabled ? "Frame Stepper: ON" : "Frame Stepper: OFF",
                "goldFont.fnt", CounterState::frameStepperEnabled ? "GJ_button_01.png" : "GJ_button_06.png", 0.66f
            );
            auto fsBtn = CCMenuItemSpriteExtra::create(fsSpr, this, menu_selector(CounterMenuPopup::onToggleStepper));
            fsBtn->setPosition({0.f, -35.f});
            menu->addChild(fsBtn);

        } else if (CounterState::activeTab == MenuTab::Rows) {
            // Rows Tab (Jade Counter Style: Change rows, add rows like 17+ or 17..10000)
            std::string listText;
            for (size_t i = 0; i < CounterState::rowDefs.size(); ++i) {
                listText += fmt::format("#{} [{}]", i + 1, CounterState::rowDefs[i].label);
                if (i + 1 < CounterState::rowDefs.size()) listText += "  ";
                if (i == 3) listText += "\n";
            }
            auto rowsListLabel = CCLabelBMFont::create(listText.c_str(), "goldFont.fnt");
            rowsListLabel->setScale(0.45f);
            rowsListLabel->setAlignment(kCCTextAlignmentCenter);
            rowsListLabel->setPosition({m_size.width / 2.f, m_size.height / 2.f + 45.f});
            m_tabContainer->addChild(rowsListLabel);

            m_editIdxInput = TextInput::create(65.f, "Row #");
            m_editIdxInput->setCommonFilter(CommonFilter::Uint);
            m_editIdxInput->setPosition({m_size.width / 2.f - 135.f, m_size.height / 2.f - 5.f});
            m_tabContainer->addChild(m_editIdxInput);

            m_minInput = TextInput::create(85.f, "Min (0-10000)");
            m_minInput->setCommonFilter(CommonFilter::Float);
            m_minInput->setPosition({m_size.width / 2.f - 45.f, m_size.height / 2.f - 5.f});
            m_tabContainer->addChild(m_minInput);

            m_maxInput = TextInput::create(95.f, "Max (<=10000)");
            m_maxInput->setCommonFilter(CommonFilter::Float);
            m_maxInput->setPosition({m_size.width / 2.f + 55.f, m_size.height / 2.f - 5.f});
            m_tabContainer->addChild(m_maxInput);

            auto add17Spr = ButtonSprite::create("+17+", "goldFont.fnt", "GJ_button_01.png", 0.55f);
            auto add17Btn = CCMenuItemSpriteExtra::create(add17Spr, this, menu_selector(CounterMenuPopup::onAdd17PlusRow));
            add17Btn->setPosition({155.f, -5.f});
            menu->addChild(add17Btn);

            auto addRowSpr = ButtonSprite::create("Add Row", "goldFont.fnt", "GJ_button_01.png", 0.58f);
            auto addRowBtn = CCMenuItemSpriteExtra::create(addRowSpr, this, menu_selector(CounterMenuPopup::onAddCustomRow));
            addRowBtn->setPosition({-125.f, -58.f});
            menu->addChild(addRowBtn);

            auto changeRowSpr = ButtonSprite::create("Change Row #", "goldFont.fnt", "GJ_button_02.png", 0.58f);
            auto changeRowBtn = CCMenuItemSpriteExtra::create(changeRowSpr, this, menu_selector(CounterMenuPopup::onChangeRow));
            changeRowBtn->setPosition({0.f, -58.f});
            menu->addChild(changeRowBtn);

            auto resetRowsSpr = ButtonSprite::create("Reset Rows", "goldFont.fnt", "GJ_button_06.png", 0.58f);
            auto resetRowsBtn = CCMenuItemSpriteExtra::create(resetRowsSpr, this, menu_selector(CounterMenuPopup::onResetRows));
            resetRowsBtn->setPosition({125.f, -58.f});
            menu->addChild(resetRowsBtn);
        }

        refreshStatus();
    }

    void onTabMain(CCObject*) { CounterState::activeTab = MenuTab::Main; rebuildTabUI(); }
    void onTabPractice(CCObject*) { CounterState::activeTab = MenuTab::PracticeTools; rebuildTabUI(); }
    void onTabRows(CCObject*) { CounterState::activeTab = MenuTab::Rows; rebuildTabUI(); }

    void onAdd17PlusRow(CCObject*) {
        CounterState::rowDefs.push_back({"17+", 17.0, 10000.0, 0});
        CounterState::saveRowDefs();
        rebuildTabUI();
        Notification::create("Added 17+ row (17 to 10000)!", NotificationIcon::Success)->show();
    }

    void onAddCustomRow(CCObject*) {
        if (!m_minInput || !m_maxInput) return;
        double mn = std::clamp(std::atof(m_minInput->getString().c_str()), 0.0, 10000.0);
        std::string maxStr = m_maxInput->getString();
        double mx = maxStr.empty() ? 10000.0 : std::clamp(std::atof(maxStr.c_str()), 0.0, 10000.0);
        if (mx < mn) std::swap(mn, mx);

        std::string lbl = (mx >= 10000.0)
            ? fmt::format("{:.0f}+", mn)
            : fmt::format("{:.0f}-{:.0f}", mn, mx);

        CounterState::rowDefs.push_back({lbl, mn, mx, 0});
        CounterState::saveRowDefs();
        rebuildTabUI();
        Notification::create(fmt::format("Added row [{}]!", lbl), NotificationIcon::Success)->show();
    }

    void onChangeRow(CCObject*) {
        if (!m_editIdxInput || !m_minInput || !m_maxInput) return;
        int idx = std::atoi(m_editIdxInput->getString().c_str()) - 1;
        if (idx < 0 || idx >= int(CounterState::rowDefs.size())) {
            FLAlertLayer::create("Change Row", "Enter a valid Row # (1 to total rows).", "OK")->show();
            return;
        }
        double mn = std::clamp(std::atof(m_minInput->getString().c_str()), 0.0, 10000.0);
        std::string maxStr = m_maxInput->getString();
        double mx = maxStr.empty() ? 10000.0 : std::clamp(std::atof(maxStr.c_str()), 0.0, 10000.0);
        if (mx < mn) std::swap(mn, mx);

        std::string lbl = (mx >= 10000.0)
            ? fmt::format("{:.0f}+", mn)
            : fmt::format("{:.0f}-{:.0f}", mn, mx);

        CounterState::rowDefs[idx] = {lbl, mn, mx, 0};
        CounterState::saveRowDefs();
        rebuildTabUI();
        Notification::create(fmt::format("Updated Row #{} to [{}]!", idx + 1, lbl), NotificationIcon::Success)->show();
    }

    void onResetRows(CCObject*) {
        CounterState::rowDefs = {
            {"0-1", 0.0, 1.0, 0},
            {"1-2", 1.01, 2.0, 0},
            {"2-3", 2.01, 3.0, 0},
            {"3-4", 3.01, 4.0, 0},
            {"5-6", 5.0, 6.0, 0},
            {"7-9", 7.0, 9.0, 0},
            {"10-16", 10.0, 16.0, 0},
            {"17+", 17.0, 10000.0, 0}
        };
        CounterState::saveRowDefs();
        rebuildTabUI();
        Notification::create("Rows reset to defaults!", NotificationIcon::Info)->show();
    }

    void refreshStatus() {
        const auto& target = !CounterState::savedClicks.empty()
            ? CounterState::savedClicks
            : CounterState::currentClicks;

        if (CounterState::isAnalyzing && !target.empty()) {
            int pct = int((CounterState::analysisIndex * 100) / target.size());
            m_statusLabel->setString(
                fmt::format("Analyzing 240Hz... {}% ({}/{}) | Pause or Leave to save",
                pct, CounterState::analysisIndex, target.size()).c_str()
            );
        } else if (CounterState::analysisIndex > 0 && CounterState::analysisIndex < target.size()) {
            int pct = int((CounterState::analysisIndex * 100) / target.size());
            m_statusLabel->setString(
                fmt::format("Saved Analysis Paused at {}% - Press Analyze to continue!", pct).c_str()
            );
        } else {
            m_statusLabel->setString(
                fmt::format("240Hz (1) Input+Frame Fix | Macro Actions: {} | Drag ADM icon to move",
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
                double gap = (CounterState::analysisPrevPressFrame >= 0.0)
                    ? (act.frame - CounterState::analysisPrevPressFrame)
                    : act.frame;
                CounterState::savedAnalysis.addDelta(gap, true);
                CounterState::analysisPrevPressFrame = act.frame;
            } else {
                double gap = (CounterState::analysisPrevReleaseFrame >= 0.0)
                    ? (act.frame - CounterState::analysisPrevReleaseFrame)
                    : act.frame;
                CounterState::savedAnalysis.addDelta(gap, false);
                CounterState::analysisPrevReleaseFrame = act.frame;
            }
        }

        refreshStatus();

        if (CounterState::analysisIndex >= target.size()) {
            CounterState::isAnalyzing = false;
            CounterState::analysisPaused = false;
            std::string report = NanGDAnalyzerHelper::buildNanGDReport(CounterState::savedAnalysis);
            FLAlertLayer::create("NanGD Frame Analysis (240Hz)", report, "OK")->show();
            CounterState::analysisIndex = 0;
            CounterState::analysisPrevPressFrame = -1.0;
            CounterState::analysisPrevReleaseFrame = -1.0;
            CounterState::savedAnalysis.rows = CounterState::rowDefs;
            CounterState::savedAnalysis.resetCounts();
            refreshStatus();
        }
    }

    void onRecord(CCObject*) {
        CounterState::mode = CounterMode::Record;
        CounterState::currentClicks.clear();
        CounterState::playbackIndex = 0;
        Notification::create("Recording started at 240Hz!", NotificationIcon::Info)->show();
        this->onClose(nullptr);
    }

    void onStopAndSave(CCObject*) {
        if (CounterState::currentClicks.empty() && CounterState::savedClicks.empty()) {
            FLAlertLayer::create("Stop & Save", "No clicks or releases recorded yet!", "OK")->show();
            return;
        }
        if (!CounterState::currentClicks.empty()) {
            CounterState::savedClicks = CounterState::currentClicks;
            CounterState::saveRecordingToMacros();
        }
        CounterState::mode = CounterMode::None;
        CounterState::analysisIndex = 0;
        CounterState::analysisPrevPressFrame = -1.0;
        CounterState::analysisPrevReleaseFrame = -1.0;
        CounterState::savedAnalysis.rows = CounterState::rowDefs;
        CounterState::savedAnalysis.resetCounts();
        refreshStatus();
        Notification::create(
            fmt::format("Saved {} actions to macros folder!", CounterState::savedClicks.size()),
            NotificationIcon::Success
        )->show();
    }

    void onOpenMacros(CCObject*) {
        auto dir = CounterState::getMacrosDir();
        file::openFolder(dir.string());
    }

    void onAnalyze(CCObject*) {
        CounterState::loadSettingsAndMacros();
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
            CounterState::analysisPrevPressFrame = -1.0;
            CounterState::analysisPrevReleaseFrame = -1.0;
            CounterState::savedAnalysis.rows = CounterState::rowDefs;
            CounterState::savedAnalysis.resetCounts();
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
        CounterState::loadSettingsAndMacros();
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
                Notification::create("Watch active (240Hz Input+Frame Fix)!", NotificationIcon::Success)->show();
        this->onClose(nullptr);
    }
    void onToggleHitboxes(CCObject*) {
        CounterState::hitboxesEnabled = !CounterState::hitboxesEnabled;
        rebuildTabUI();
    }

    void onToggleHitborders(CCObject*) {
        CounterState::hitbordersEnabled = !CounterState::hitbordersEnabled;
        rebuildTabUI();
    }

    void onToggleStepper(CCObject*) {
        CounterState::frameStepperEnabled = !CounterState::frameStepperEnabled;
        CounterState::stepOneFrameRequested = false;
        rebuildTabUI();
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

struct JadeCircleMarker {
    CCPoint pos;
    bool isPress;
};

class $modify(MyPlayLayer, PlayLayer) {
    struct Fields {
        int m_physicsTick = 0;
        double m_lastActionFrame = 0.0;
        int m_pressCount = 0;
        int m_releaseCount = 0;
        CCLabelBMFont* m_counterLabel = nullptr;
        CCDrawNode* m_hitboxDraw = nullptr;
        CCDrawNode* m_jadeCircleDraw = nullptr;
        std::vector<JadeCircleMarker> m_jadeCircles;
        CCMenu* m_stepperMenu = nullptr;
        std::vector<int> m_checkpointTicks;
    };

    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;

        CounterState::loadSettingsAndMacros();
        auto winSize = CCDirector::sharedDirector()->getWinSize();

        m_fields->m_counterLabel = CCLabelBMFont::create("", "goldFont.fnt");
        m_fields->m_counterLabel->setAnchorPoint({0.f, 1.f});
        m_fields->m_counterLabel->setAlignment(kCCTextAlignmentLeft);
        m_fields->m_counterLabel->setPosition({34.f, winSize.height - 32.f});
        m_fields->m_counterLabel->setScale(0.52f);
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

        m_fields->m_jadeCircleDraw = CCDrawNode::create();
        m_fields->m_jadeCircleDraw->setZOrder(999);
        if (m_objectLayer) {
            m_objectLayer->addChild(m_fields->m_jadeCircleDraw);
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

    void updateHitboxesAndBorders() {
        if (!m_fields->m_hitboxDraw) return;
        m_fields->m_hitboxDraw->clear();

        if ((!CounterState::hitboxesEnabled && !CounterState::hitbordersEnabled) || !m_player1) return;

        float borderWidth = CounterState::hitbordersEnabled ? 2.2f : 1.0f;
        float fillAlpha = CounterState::hitboxesEnabled ? 0.22f : 0.0f;

        auto drawBox = [&](CCRect rect, ccColor4F color) {
            CCPoint verts[4] = {
                {rect.getMinX(), rect.getMinY()},
                {rect.getMinX(), rect.getMaxY()},
                {rect.getMaxX(), rect.getMaxY()},
                {rect.getMaxX(), rect.getMinY()}
            };
            m_fields->m_hitboxDraw->drawPolygon(
                verts, 4,
                {color.r, color.g, color.b, fillAlpha},
                borderWidth, color
            );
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
                drawBox(obj->getObjectRect(), {0.2f, 0.55f, 1.f, 0.85f});
            }
        }
    }

    void updateJadeClickCircles() {
        if (!m_fields->m_jadeCircleDraw) return;
        m_fields->m_jadeCircleDraw->clear();

        for (const auto& marker : m_fields->m_jadeCircles) {
            ccColor4F fillCol = marker.isPress
                ? ccColor4F{1.f, 0.85f, 0.1f, 0.50f}
                : ccColor4F{0.1f, 0.9f, 1.f, 0.45f};
            ccColor4F ringCol = marker.isPress
                ? ccColor4F{1.f, 0.9f, 0.2f, 0.95f}
                : ccColor4F{0.2f, 0.95f, 1.f, 0.95f};

            m_fields->m_jadeCircleDraw->drawDot(marker.pos, 6.5f, fillCol);
            const int segs = 18;
            CCPoint ring[segs];
            for (int i = 0; i < segs; ++i) {
                float angle = (2.f * 3.1415926f * i) / segs;
                ring[i] = CCPoint{marker.pos.x + std::cos(angle) * 9.5f, marker.pos.y + std::sin(angle) * 9.5f};
            }
            m_fields->m_jadeCircleDraw->drawPolygon(ring, segs, {0.f, 0.f, 0.f, 0.f}, 1.2f, ringCol);
        }
    }

    void updateCounterDisplay() {
        if (!m_fields->m_counterLabel) return;

        double currentFrame = double(m_fields->m_physicsTick);

        if (CounterState::mode == CounterMode::Watch) {
            auto summary = CounterState::computeSummaryUpTo(
                CounterState::savedClicks,
                CounterState::playbackIndex
            );
            std::string text = fmt::format(
                "[WATCH 240Hz] Frame: {:.0f} | C:{} R:{}\n{}",
                currentFrame,
                summary.totalPresses,
                summary.totalReleases,
                summary.formatRows()
            );
            m_fields->m_counterLabel->setString(text.c_str());
        } else if (CounterState::mode == CounterMode::Record) {
            double delta = currentFrame - m_fields->m_lastActionFrame;
            std::string text = fmt::format(
                "[REC 240Hz] C:{} R:{} | Frame: {:.0f} (+{:.0f}f)",
                m_fields->m_pressCount,
                m_fields->m_releaseCount,
                currentFrame,
                delta
            );
            m_fields->m_counterLabel->setString(text.c_str());
        } else {
            m_fields->m_counterLabel->setString(
                fmt::format("240Hz | Frame: {:.0f} | C:{} R:{}",
                currentFrame, m_fields->m_pressCount, m_fields->m_releaseCount).c_str()
            );
        }
    }
    void postUpdate(float dt) {
        if (m_fields->m_stepperMenu) {
            m_fields->m_stepperMenu->setVisible(CounterState::frameStepperEnabled);
        }

        if (CounterState::frameStepperEnabled) {
            if (!CounterState::stepOneFrameRequested) {
                updateHitboxesAndBorders();
                updateJadeClickCircles();
                return;
            }
            CounterState::stepOneFrameRequested = false;
            dt = 1.f / 60.f;
        }

        PlayLayer::postUpdate(dt);
        updateHitboxesAndBorders();
        updateJadeClickCircles();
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
                int presses = 0, releases = 0;
                for (const auto& c : CounterState::currentClicks) {
                    if (c.down) presses++; else releases++;
                }
                m_fields->m_pressCount = presses;
                m_fields->m_releaseCount = releases;
                m_fields->m_lastActionFrame = CounterState::currentClicks.empty()
                    ? 0.0
                    : CounterState::currentClicks.back().frame;
                if (m_fields->m_jadeCircles.size() > CounterState::currentClicks.size()) {
                    m_fields->m_jadeCircles.resize(CounterState::currentClicks.size());
                }
            }
        } else {
            m_fields->m_physicsTick = 0;
            m_fields->m_lastActionFrame = 0.0;
            m_fields->m_pressCount = 0;
            m_fields->m_releaseCount = 0;
            m_fields->m_checkpointTicks.clear();
            m_fields->m_jadeCircles.clear();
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

                if (m_player1) {
                    m_fields->m_jadeCircles.push_back({{action.x, action.y}, action.down});
                }

                CounterState::isReplayingInput = true;
                GJBaseGameLayer::handleButton(action.down, 1, true);
                CounterState::isReplayingInput = false;

                CounterState::playbackIndex++;
            }
        }
        updateCounterDisplay();
        m_fields->m_physicsTick++;
    }

    void handleInputEvent(bool down) {
        if (CounterState::isReplayingInput) return;

        double currentFrame = double(m_fields->m_physicsTick);

        if (m_player1) {
            m_fields->m_jadeCircles.push_back({m_player1->getPosition(), down});
        }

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

        m_fields->m_lastActionFrame = currentFrame;
        if (down) m_fields->m_pressCount++;
        else m_fields->m_releaseCount++;
        updateCounterDisplay();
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

        CounterState::loadSettingsAndMacros();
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
