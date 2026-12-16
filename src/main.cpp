#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <cmath>
#include <cctype>
#include <unordered_map>

#ifdef GEODE_IS_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

using namespace geode::prelude;

// ---------------------------------------------------------------------------
// Shared state
// ---------------------------------------------------------------------------
namespace {
    constexpr int ID_BLUE = 84;
    constexpr int ID_GREEN_DASH = 1704;
    constexpr int ID_PINK_DASH = 1751;
    constexpr int MENU_TAG = 9100;

    struct State {
        PlayLayer* owner = nullptr;
        std::unordered_map<int, std::vector<GameObject*>> byId;   // orbs we care about, by object id
        bool pressed = false;              // we are currently holding a click
        GameObject* lastTarget = nullptr;
        float lastOrbY = 0.f;
        bool prevMenuKey = false;
        bool showMenu = false;             // K was pressed, show the menu on the pause screen
        int openSub = 0;                   // which options panel is open (0 = none)
        bool inReset = false;              // level is (re)setting up, allow gravity changes
    };
    State g;

    bool opt(char const* k) { return Mod::get()->getSettingValue<bool>(k); }
    int64_t num(char const* k) { return Mod::get()->getSettingValue<int64_t>(k); }

#ifdef GEODE_IS_WINDOWS
    int parseKey(std::string s) {
        for (auto& c : s) c = (char)std::toupper((unsigned char)c);
        if (s.size() == 1) {
            char c = s[0];
            if (std::isalnum((unsigned char)c)) return c;
            if (c == '=') return VK_OEM_PLUS;
            if (c == '-') return VK_OEM_MINUS;
        }
        if (s.size() >= 2 && s[0] == 'F') {
            try {
                int n = std::stoi(s.substr(1));
                if (n >= 1 && n <= 12) return VK_F1 + (n - 1);
            } catch (...) {}
        }
        return 0;
    }
    bool keyHeld(int vk) {
        return vk != 0 && GetActiveWindow() && (GetAsyncKeyState(vk) & 0x8000);
    }
#endif

    // Clicks go through the game's own input path so macro bots (xdBot etc.) record them.
    void sendClick(GJBaseGameLayer* gl, bool down) {
        gl->handleButton(down, 1, true);
    }

    // ---- black orb UFO follow ------------------------------------------------
    void ufoFollow(GJBaseGameLayer* gl, PlayerObject* p, float dt, bool justReleased) {
        float range = (float)num("range");
        float lockRadius = (float)num("lock-radius");
        float px = p->getPositionX();
        float py = p->getPositionY();

        GameObject* target = nullptr;
        float bestAbs = 1e9f, bestDx = 0.f;
        auto it = g.byId.find((int)num("orb-id"));
        if (it != g.byId.end()) {
            for (auto o : it->second) {
                float dx = o->getPositionX() - px;
                if (dx < -lockRadius || dx > range) continue;
                if (std::fabs(dx) < bestAbs) { bestAbs = std::fabs(dx); bestDx = dx; target = o; }
            }
        }
        if (!target) { g.lastTarget = nullptr; return; }

        float orbY = target->getPositionY();
        float orbVy = 0.f;
        if (g.lastTarget == target && dt > 0.f) orbVy = (orbY - g.lastOrbY) / dt;
        g.lastTarget = target;
        g.lastOrbY = orbY;

        bool hitOrb = opt("hit-orb");
        bool macroSafe = opt("macro-safe");

        // hard lock (teleports the UFO; cannot be recorded in a macro, so off in clicks-only mode)
        if (!macroSafe && opt("lock-mode") && std::fabs(bestDx) <= lockRadius) {
            p->setPositionY(orbY);
            p->m_yVelocity = 0.0;
            if (hitOrb && !justReleased && std::fabs(bestDx) < 18.f) {
                sendClick(gl, true);
                g.pressed = true;
            }
            return;
        }

        if (justReleased) return;
        float dir = p->m_isUpsideDown ? -1.f : 1.f;
        float dy = (orbY - py) * dir;
        float vy = (float)p->m_yVelocity;
        float relVy = vy - orbVy * dir;

        bool flap = false;
        if (dy - relVy * 0.12f > 4.f) flap = true;
        if (hitOrb && std::fabs(bestDx) < 18.f && std::fabs(dy) < 12.f) flap = true;
        if (flap) {
            sendClick(gl, true);
            g.pressed = true;
        }
    }

    // ---- spam near orbs ------------------------------------------------------
    bool nearAny(PlayerObject* p, std::vector<int> const& ids) {
        float px = p->getPositionX();
        float py = p->getPositionY();
        float range = (float)num("spam-range");
        for (int id : ids) {
            auto it = g.byId.find(id);
            if (it == g.byId.end()) continue;
            for (auto o : it->second) {
                float dx = o->getPositionX() - px;
                float dy = o->getPositionY() - py;
                if (dx > -30.f && dx < range && std::fabs(dy) < 120.f) return true;
            }
        }
        return false;
    }

    // ---- one bot step, run right before each physics step --------------------
    void botStep(GJBaseGameLayer* gl, float dt) {
        auto pl = PlayLayer::get();
        if (!pl || g.owner != pl || static_cast<GJBaseGameLayer*>(pl) != gl) return;

        auto p = gl->m_player1;
        if (!p || p->m_isDead) { g.pressed = false; g.lastTarget = nullptr; return; }

        // a click is a one-tick pulse: release what we pressed last tick
        bool justReleased = false;
        if (g.pressed) {
            sendClick(gl, false);
            g.pressed = false;
            justReleased = true;
        }

        bool ufoOn = opt("ufo-follow");
        bool waveOn = opt("wave-spam");
        bool spamOn = opt("orb-spam");
        if (!ufoOn && !waveOn && !spamOn) return;

        if (p->m_isBird && ufoOn) {
            ufoFollow(gl, p, dt, justReleased);
            return;
        }
        g.lastTarget = nullptr;

        std::vector<int> ids;
        if (p->m_isDart && waveOn) {
            if (opt("wave-green")) ids.push_back(ID_GREEN_DASH);
            if (opt("wave-blue")) ids.push_back(ID_BLUE);
            if (opt("wave-pink")) ids.push_back(ID_PINK_DASH);
        } else if (spamOn) {
            if (opt("spam-blue")) ids.push_back(ID_BLUE);
            if (opt("spam-pink")) ids.push_back(ID_PINK_DASH);
        }
        if (ids.empty() || justReleased) return;

        if (nearAny(p, ids)) {
            sendClick(gl, true);
            g.pressed = true;
        }
    }
}

// ---------------------------------------------------------------------------
// Run the bot right before each physics step
// ---------------------------------------------------------------------------
class $modify(OrbFollowBase, GJBaseGameLayer) {
#if GEODE_COMP_GD_VERSION == 22074
    void processCommands(float dt) {
        botStep(this, dt);
        GJBaseGameLayer::processCommands(dt);
    }
#else
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        botStep(this, dt);
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
#endif
};

// ---------------------------------------------------------------------------
// Maintain gravity: ignore gravity flips (portals, pads, orbs) while playing
// ---------------------------------------------------------------------------
class $modify(OrbFollowPlayer, PlayerObject) {
    void flipGravity(bool flip, bool noEffects) {
        if (!g.inReset && g.owner && opt("maintain-gravity")) {
            auto pl = PlayLayer::get();
            if (pl && (this == pl->m_player1 || this == pl->m_player2)) return;
        }
        PlayerObject::flipGravity(flip, noEffects);
    }
};

// ---------------------------------------------------------------------------
// Level setup + menu hotkey
// ---------------------------------------------------------------------------
class $modify(UfoFollowLayer, PlayLayer) {
    void setupHasCompleted() {
        g.inReset = true;
        PlayLayer::setupHasCompleted();
        g.inReset = false;

        g.owner = this;
        g.byId.clear();
        g.pressed = false;
        g.lastTarget = nullptr;
        int black = (int)num("orb-id");
        for (auto obj : CCArrayExt<GameObject*>(m_objects)) {
            if (!obj) continue;
            int id = obj->m_objectID;
            if (id == black || id == ID_BLUE || id == ID_GREEN_DASH || id == ID_PINK_DASH) {
                g.byId[id].push_back(obj);
            }
        }
    }

    void resetLevel() {
        g.inReset = true;
        PlayLayer::resetLevel();
        g.inReset = false;
        g.pressed = false;
        g.lastTarget = nullptr;
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
#ifdef GEODE_IS_WINDOWS
        int vk = parseKey(Mod::get()->getSettingValue<std::string>("menu-key"));
        bool key = keyHeld(vk);
        if (key && !g.prevMenuKey) {
            g.showMenu = true;
            this->pauseGame(false);   // the menu lives on the pause screen so you get a mouse cursor
        }
        g.prevMenuKey = key;
#endif
    }
};

// ---------------------------------------------------------------------------
// The menu (shown on the pause screen when the menu key was pressed)
// ---------------------------------------------------------------------------
class $modify(OrbFollowPause, PauseLayer) {
    void addRow(CCNode* root, CCMenu* menu, char const* label, char const* key,
                int arrowTag, float cx, float y, float w) {
        auto toggler = CCMenuItemToggler::createWithStandardSprites(this, menu_selector(OrbFollowPause::onOrbToggle), 0.55f);
        toggler->toggle(opt(key));
        toggler->setUserObject("k", CCString::create(key));
        toggler->setPosition({cx - w / 2 + 22.f, y});
        menu->addChild(toggler);

        auto text = CCLabelBMFont::create(label, "bigFont.fnt");
        text->setScale(0.36f);
        text->setAnchorPoint({0.f, 0.5f});
        text->setPosition({cx - w / 2 + 40.f, y});
        root->addChild(text, 2);

        if (arrowTag) {
            auto spr = CCSprite::createWithSpriteFrameName("GJ_arrow_03_001.png");
            spr->setFlipX(true);
            spr->setScale(0.4f);
            auto arrow = CCMenuItemSpriteExtra::create(spr, this, menu_selector(OrbFollowPause::onOrbArrow));
            arrow->setTag(arrowTag);
            arrow->setPosition({cx + w / 2 - 20.f, y});
            menu->addChild(arrow);
        }
    }

    CCNode* makePanel(CCNode* root, char const* title, float cx, float cy, float w, float h) {
        auto bg = CCScale9Sprite::create("square02b_001.png", {0, 0, 80, 80});
        bg->setColor({10, 10, 14});
        bg->setOpacity(215);
        bg->setContentSize({w, h});
        bg->setPosition({cx, cy});
        root->addChild(bg, 0);

        auto t = CCLabelBMFont::create(title, "goldFont.fnt");
        t->setScale(0.5f);
        t->setPosition({cx, cy + h / 2 - 16.f});
        root->addChild(t, 2);
        return bg;
    }

    void buildOrbMenu() {
        auto win = CCDirector::get()->getWinSize();
        auto root = CCNode::create();
        root->setTag(MENU_TAG);
        this->addChild(root, 100);

        auto menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        root->addChild(menu, 3);

        // main panel (left side)
        float w = 250.f, h = 170.f;
        float cx = 20.f + w / 2.f;
        float cy = win.height / 2.f;
        makePanel(root, "L4AT Utils", cx, cy, w, h);
        addRow(root, menu, "Maintain Gravity",        "maintain-gravity", 0, cx, cy + 35.f, w);
        addRow(root, menu, "Auto Moving Wave Spam",   "wave-spam",        2, cx, cy + 5.f,  w);
        addRow(root, menu, "Auto Moving Black Orb UFO","ufo-follow",      1, cx, cy - 25.f, w);
        addRow(root, menu, "Auto Moving Orb Spam",    "orb-spam",         3, cx, cy - 55.f, w);

        // close button
        auto closeSpr = CCSprite::createWithSpriteFrameName("GJ_closeBtn_001.png");
        closeSpr->setScale(0.5f);
        auto closeBtn = CCMenuItemSpriteExtra::create(closeSpr, this, menu_selector(OrbFollowPause::onOrbClose));
        closeBtn->setPosition({cx + w / 2 - 6.f, cy + h / 2 - 6.f});
        menu->addChild(closeBtn);

        // options panel (right of the main one)
        if (g.openSub) {
            float sw = 250.f;
            float scx = cx + w / 2.f + 6.f + sw / 2.f;
            int rows = (g.openSub == 3) ? 2 : 3;
            float sh = 44.f + rows * 30.f;
            if (g.openSub == 1) {
                makePanel(root, "UFO options", scx, cy, sw, sh);
                addRow(root, menu, "Clicks only (macro)", "macro-safe", 0, scx, cy + sh / 2 - 44.f, sw);
                addRow(root, menu, "Lock on orb",         "lock-mode",  0, scx, cy + sh / 2 - 74.f, sw);
                addRow(root, menu, "Click orb",           "hit-orb",    0, scx, cy + sh / 2 - 104.f, sw);
            } else if (g.openSub == 2) {
                makePanel(root, "Wave spam orbs", scx, cy, sw, sh);
                addRow(root, menu, "Green dash orbs", "wave-green", 0, scx, cy + sh / 2 - 44.f, sw);
                addRow(root, menu, "Blue orbs",       "wave-blue",  0, scx, cy + sh / 2 - 74.f, sw);
                addRow(root, menu, "Pink dash orbs",  "wave-pink",  0, scx, cy + sh / 2 - 104.f, sw);
            } else {
                makePanel(root, "Orb spam orbs", scx, cy, sw, sh);
                addRow(root, menu, "Blue orbs",      "spam-blue", 0, scx, cy + sh / 2 - 44.f, sw);
                addRow(root, menu, "Pink dash orbs", "spam-pink", 0, scx, cy + sh / 2 - 74.f, sw);
            }
        }
    }

    void customSetup() {
        PauseLayer::customSetup();
        if (g.showMenu) {
            g.showMenu = false;
            g.openSub = 0;
            this->buildOrbMenu();
        }
    }

    // note: inside a toggler callback isToggled() still holds the state from BEFORE the click
    void onOrbToggle(CCObject* s) {
        auto toggler = static_cast<CCMenuItemToggler*>(s);
        auto key = static_cast<CCString*>(toggler->getUserObject("k"));
        if (key) Mod::get()->setSettingValue<bool>(key->getCString(), !toggler->isToggled());
    }

    void onOrbArrow(CCObject* s) {
        int tag = static_cast<CCNode*>(s)->getTag();
        g.openSub = (g.openSub == tag) ? 0 : tag;
        this->removeChildByTag(MENU_TAG);
        this->buildOrbMenu();
    }

    void onOrbClose(CCObject*) {
        g.openSub = 0;
        this->removeChildByTag(MENU_TAG);
    }
};
