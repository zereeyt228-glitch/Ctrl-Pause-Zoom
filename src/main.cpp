#include <Geode/Geode.hpp>
#include <Geode/modify/CCKeyboardDispatcher.hpp>
#include <Geode/modify/CCMouseDispatcher.hpp>
#include <Geode/modify/CCTouchDispatcher.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace {
struct ZoomState {
    bool active = false;
    bool menuHidden = false;
    bool savedTransform = false;
    float origScale = 1.f;
    CCPoint origPos = {0.f, 0.f};
    CCPoint origAnchor = {0.5f, 0.5f};
    bool origIgnoreAnchor = false;
    float currentZoom = 1.f;

    bool dragging = false;
    CCPoint lastDragPos = {0.f, 0.f};

    PauseLayer* pauseLayer = nullptr;
};

ZoomState g_state;

PauseLayer* getActivePauseLayer() {
    if (g_state.pauseLayer) {
        return g_state.pauseLayer;
    }
    if (auto scene = CCDirector::get()->getRunningScene()) {
        return scene->getChildByType<PauseLayer>(0);
    }
    return nullptr;
}

void savePlayLayerTransform(PlayLayer* pl) {
    if (g_state.savedTransform || !pl) return;
    g_state.origScale = pl->getScale();
    g_state.origPos = pl->getPosition();
    g_state.origAnchor = pl->getAnchorPoint();
    g_state.origIgnoreAnchor = pl->isIgnoreAnchorPointForPosition();
    g_state.savedTransform = true;
}

void resetZoomState(bool restoreMenu = true) {
    if (auto pl = PlayLayer::get()) {
        if (g_state.savedTransform) {
            pl->setScale(g_state.origScale);
            pl->setPosition(g_state.origPos);
            pl->setAnchorPoint(g_state.origAnchor);
            pl->ignoreAnchorPointForPosition(g_state.origIgnoreAnchor);
        }
    }

    if (restoreMenu && g_state.menuHidden) {
        if (auto pause = getActivePauseLayer()) {
            pause->setVisible(true);
        }
    }

    g_state.active = false;
    g_state.menuHidden = false;
    g_state.savedTransform = false;
    g_state.currentZoom = 1.f;
    g_state.dragging = false;
}

void setPauseMenuVisible(bool visible) {
    if (auto pause = getActivePauseLayer()) {
        pause->setVisible(visible);
        g_state.menuHidden = !visible;
    }
}

void applyZoomAtPoint(PlayLayer* pl, float targetZoom, CCPoint screenPos) {
    if (!pl) return;
    savePlayLayerTransform(pl);

    float minZoom = static_cast<float>(Mod::get()->getSettingValue<double>("min-zoom"));
    float maxZoom = static_cast<float>(Mod::get()->getSettingValue<double>("max-zoom"));
    targetZoom = std::clamp(targetZoom, minZoom, maxZoom);

    // Keep anchor at bottom-left while transforming so math stays simple and exact
    if (pl->isIgnoreAnchorPointForPosition() || pl->getAnchorPoint() != CCPoint{0.f, 0.f}) {
        CCPoint worldPos = pl->convertToNodeSpace(screenPos);
        float newScale = g_state.origScale * targetZoom;
        pl->ignoreAnchorPointForPosition(false);
        pl->setAnchorPoint({0.f, 0.f});
        pl->setScale(newScale);
        // Position PlayLayer so worldPos stays under screenPos
        pl->setPosition({
            screenPos.x - worldPos.x * newScale,
            screenPos.y - worldPos.y * newScale
        });
    } else {
        CCPoint worldPos = pl->convertToNodeSpace(screenPos);
        float newScale = g_state.origScale * targetZoom;
        pl->setScale(newScale);
        pl->setPosition({
            screenPos.x - worldPos.x * newScale,
            screenPos.y - worldPos.y * newScale
        });
    }

    g_state.currentZoom = targetZoom;
    g_state.active = (std::fabs(targetZoom - 1.f) > 0.005f);
}
} // namespace

class $modify(CPZPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        g_state.pauseLayer = this;
        resetZoomState(false);
    }

    void onExit() {
        resetZoomState(true);
        if (g_state.pauseLayer == this) {
            g_state.pauseLayer = nullptr;
        }
        PauseLayer::onExit();
    }
};

class $modify(CPZPlayLayer, PlayLayer) {
    void onQuit() {
        resetZoomState(true);
        g_state.pauseLayer = nullptr;
        PlayLayer::onQuit();
    }

    void resume() {
        resetZoomState(true);
        PlayLayer::resume();
    }
};

class $modify(CPZMouseDispatcher, CCMouseDispatcher) {
    bool dispatchScrollMSG(float y, float x) {
        auto pl = PlayLayer::get();
        auto pause = getActivePauseLayer();

        if (pl && pause) {
            bool ctrlHeld = CCKeyboardDispatcher::get()->getControlKeyPressed();
            if (ctrlHeld) {
                // GD passes scroll delta in y (sign depends on platform/wheel direction)
                float delta = -y;
                if (std::fabs(delta) < 0.0001f) {
                    return true;
                }

                float sensitivity = static_cast<float>(
                    Mod::get()->getSettingValue<double>("zoom-sensitivity")
                );
                float factor = std::exp(delta * sensitivity * 0.15f);
                float targetZoom = g_state.currentZoom * factor;

                CCPoint mousePos = getMousePos();
                applyZoomAtPoint(pl, targetZoom, mousePos);

                // Hide the pause menu immediately as soon as the user zooms with Ctrl
                if (!g_state.menuHidden && g_state.currentZoom > 1.005f) {
                    setPauseMenuVisible(false);
                }

                // Optionally restore pause menu when zoomed back out to 1.0x
                bool showOnZoomOut = Mod::get()->getSettingValue<bool>("show-menu-on-zoom-out");
                if (showOnZoomOut && g_state.currentZoom <= 1.01f && g_state.menuHidden) {
                    resetZoomState(true);
                }

                return true;
            }
        }

        return CCMouseDispatcher::dispatchScrollMSG(y, x);
    }
};

class $modify(CPZKeyboardDispatcher, CCKeyboardDispatcher) {
    bool dispatchKeyboardMSG(enumKeyCodes key, bool isKeyDown, bool isKeyRepeat, double timestamp) {
        if (isKeyDown && !isKeyRepeat && g_state.menuHidden && getActivePauseLayer()) {
            // Home toggles pause menu visibility without resetting zoom
            if (key == KEY_Home) {
                setPauseMenuVisible(true);
                return true;
            }
            // Escape restores the pause menu first instead of unpausing abruptly
            if (key == KEY_Escape) {
                resetZoomState(true);
                return true;
            }
        }
        return CCKeyboardDispatcher::dispatchKeyboardMSG(key, isKeyDown, isKeyRepeat, timestamp);
    }
};

class $modify(CPZTouchDispatcher, CCTouchDispatcher) {
    void touchesBegan(CCSet* touches, CCEvent* event) {
        auto pl = PlayLayer::get();
        if (pl && g_state.menuHidden && getActivePauseLayer()) {
            bool allowLeftDrag = Mod::get()->getSettingValue<bool>("allow-left-drag-pan");
            if (allowLeftDrag && touches && touches->count() > 0) {
                if (auto touch = static_cast<CCTouch*>(touches->anyObject())) {
                    g_state.dragging = true;
                    g_state.lastDragPos = touch->getLocation();
                    return;
                }
            }
        }
        CCTouchDispatcher::touchesBegan(touches, event);
    }

    void touchesMoved(CCSet* touches, CCEvent* event) {
        auto pl = PlayLayer::get();
        if (pl && g_state.dragging && g_state.menuHidden && getActivePauseLayer()) {
            if (touches && touches->count() > 0) {
                if (auto touch = static_cast<CCTouch*>(touches->anyObject())) {
                    CCPoint cur = touch->getLocation();
                    CCPoint diff = cur - g_state.lastDragPos;
                    g_state.lastDragPos = cur;
                    pl->setPosition(pl->getPosition() + diff);
                    return;
                }
            }
        }
        CCTouchDispatcher::touchesMoved(touches, event);
    }

    void touchesEnded(CCSet* touches, CCEvent* event) {
        if (g_state.dragging) {
            g_state.dragging = false;
            return;
        }
        CCTouchDispatcher::touchesEnded(touches, event);
    }

    void touchesCancelled(CCSet* touches, CCEvent* event) {
        if (g_state.dragging) {
            g_state.dragging = false;
            return;
        }
        CCTouchDispatcher::touchesCancelled(touches, event);
    }
};
