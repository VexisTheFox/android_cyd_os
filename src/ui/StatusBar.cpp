/**
 * @file StatusBar.cpp
 * @brief Top Status Bar implementation for CYD Android OS Shell
 */

#include "StatusBar.h"
#include "hal/DisplayHAL.h"
#include "hal/StorageHAL.h"
#include "core/Config.h"
#include "core/TimeService.h"
#include <WiFi.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace ui {

StatusBar::StatusBar()
    : m_display(nullptr),
      m_sprite(nullptr),
      m_useSprite(true),
      m_spriteAllocated(false),
      m_visible(true),
      m_dirty(true),
      m_customClockPinned(false),
      m_heapKb(192),
      m_sdMounted(false),
      m_batteryPercent(100),
      m_lastTelemetryPollMs(0) {
    strncpy(m_clock, "12:00", sizeof(m_clock) - 1);
    m_clock[sizeof(m_clock) - 1] = '\0';
}

StatusBar::~StatusBar() {
    if (m_sprite) {
        m_sprite->deleteSprite();
        delete m_sprite;
        m_sprite = nullptr;
    }
}

void StatusBar::init(TFT_eSPI* display, bool useSprite) {
    m_display = (display != nullptr) ? display : &hal::getDisplay();
    // No persistent sprite any more: render() borrows a small strip buffer only while it
    // draws (saves 9.6 KB portrait / 12.8 KB landscape of heap for the whole uptime).
    m_useSprite = useSprite;
    m_dirty = true;
}

void StatusBar::update(const char* clock, uint32_t heapKb, bool sdMounted, uint8_t batteryPercent) {
    if (clock != nullptr && strcmp(m_clock, clock) != 0) {
        strncpy(m_clock, clock, sizeof(m_clock) - 1);
        m_clock[sizeof(m_clock) - 1] = '\0';
        m_customClockPinned = true;
        m_dirty = true;
    }

    if (m_heapKb != heapKb) {
        m_heapKb = heapKb;
        m_dirty = true;
    }

    if (m_sdMounted != sdMounted) {
        m_sdMounted = sdMounted;
        m_dirty = true;
    }

    if (m_batteryPercent != batteryPercent) {
        m_batteryPercent = (batteryPercent > 100) ? 100 : batteryPercent;
        m_dirty = true;
    }
}

void StatusBar::pollTelemetry() {
    uint32_t now = millis();
    m_lastTelemetryPollMs = now;

    // 1. Live ESP32 Free Heap
    uint32_t currentHeapKb = esp_get_free_heap_size() / 1024;
    if (abs((long)currentHeapKb - (long)m_heapKb) >= 1) {
        m_heapKb = currentHeapKb;
        m_dirty = true;
    }

    // 2. Storage Subsystem Mount Status
    bool currentSD = StorageHAL::isSDMounted();
    if (m_sdMounted != currentSD) {
        m_sdMounted = currentSD;
        m_dirty = true;
    }

    // 3. Dynamic NTP Local Time Clock (or Uptime Clock before Wi-Fi NTP sync)
    core::TimeService::poll();
    if (!m_customClockPinned) {
        char autoClock[16];
        core::TimeService::formatHHMM(autoClock, sizeof(autoClock));
        if (strcmp(m_clock, autoClock) != 0) {
            strncpy(m_clock, autoClock, sizeof(m_clock) - 1);
            m_clock[sizeof(m_clock) - 1] = '\0';
            m_dirty = true;
        }
    }
}

void StatusBar::render(bool forceRedraw) {
    if (!m_visible) {
        return;
    }

    if (!forceRedraw && !m_dirty) {
        return;
    }

    if (m_display == nullptr) {
        m_display = &hal::getDisplay();
    }

    int16_t curW = m_display->width();
    bool drawn = false;

    if (m_useSprite) {
        // Flicker-free path: compose the bar in two 10-row strips in a temporary sprite
        // (max 320x10x2 = 6.4 KB, freed right after) and push each finished strip.
        // Skipped when heap is tight so a running app is never squeezed by the bar.
        static constexpr int16_t STRIP_H = STATUS_BAR_HEIGHT / 2;
        const size_t need = (size_t)curW * STRIP_H * 2;
        if (xPortGetFreeHeapSize() > need + 16384) {
            TFT_eSprite strip(m_display);
            strip.setColorDepth(16);
            if (strip.createSprite(curW, STRIP_H) != nullptr) {
                for (int16_t y = 0; y < STATUS_BAR_HEIGHT; y += STRIP_H) {
                    // datum at -y maps bar row y to strip row 0; height y+STRIP_H clips
                    // the viewport to exactly the strip
                    strip.setViewport(0, -y, curW, y + STRIP_H, true);
                    renderToTarget(strip, 0, 0);
                    strip.resetViewport();
                    strip.pushSprite(STATUS_BAR_X, STATUS_BAR_Y + y);
                }
                strip.deleteSprite();
                drawn = true;
            }
        }
    }

    if (!drawn) {
        // Direct-to-display rendering (fallback or low-memory mode)
        renderToTarget(*m_display, STATUS_BAR_X, STATUS_BAR_Y);
    }

    m_dirty = false;
}

void StatusBar::renderToTarget(TFT_eSPI& target, int16_t originX, int16_t originY) {
    int16_t barW = (m_display != nullptr) ? m_display->width() : STATUS_BAR_WIDTH;

    // 1. Background fill across current screen width (240 or 320) x 20
    target.fillRect(originX, originY, barW, STATUS_BAR_HEIGHT, STATUS_BG_COLOR);

    // 2. Accent divider line at bottom of status bar (Y=19)
    target.drawFastHLine(originX, originY + STATUS_BAR_HEIGHT - 1, barW, STATUS_LINE_COLOR);

    target.setTextDatum(TL_DATUM);
    target.setTextFont(2);

    const char* fsStr = m_sdMounted ? "SD:OK" : (StorageHAL::isLittleFSMounted() ? "LFS:OK" : "NO:FS");
    char ramBuf[24];
    char batBuf[10];
    snprintf(batBuf, sizeof(batBuf), "%u%%", m_batteryPercent);

    if (barW >= 300) {
        // Landscape 320px layout
        target.setTextColor(STATUS_CLOCK_COLOR, STATUS_BG_COLOR);
        target.drawString(m_clock, originX + 6, originY + 2);

        target.setTextColor(0xFFE0, STATUS_BG_COLOR);
        target.setTextColor(0x3EE0, STATUS_BG_COLOR);
        target.drawString("cydOS", originX + 54, originY + 2);

        snprintf(ramBuf, sizeof(ramBuf), "RAM: %luK", (unsigned long)m_heapKb);
        target.setTextColor(STATUS_RAM_COLOR, STATUS_BG_COLOR);
        target.drawString(ramBuf, originX + 130, originY + 2);

        target.setTextColor(STATUS_STORAGE_COLOR, STATUS_BG_COLOR);
        target.drawString(fsStr, originX + 220, originY + 2);

        drawBatteryGlyph(target, originX + 266, originY + 5, m_batteryPercent);
        target.setTextColor(STATUS_BATTERY_COLOR, STATUS_BG_COLOR);
        target.drawString(batBuf, originX + 280, originY + 2);
    } else {
        // Portrait 240px layout
        target.setTextColor(STATUS_CLOCK_COLOR, STATUS_BG_COLOR);
        target.drawString(m_clock, originX + 4, originY + 2);

        target.setTextColor(0xFFE0, STATUS_BG_COLOR);
        target.setTextColor(0x3EE0, STATUS_BG_COLOR);
        target.drawString("V1", originX + 46, originY + 2);

        snprintf(ramBuf, sizeof(ramBuf), "%luK", (unsigned long)m_heapKb);
        target.setTextColor(STATUS_RAM_COLOR, STATUS_BG_COLOR);
        target.drawString(ramBuf, originX + 76, originY + 2);

        // Live 802.11 Wi-Fi indicator glyph (X=118): Green=Connected, Cyan=Enabled, Gray=Off
        uint16_t wfCol = 0x4208;
        if (Config::getInstance().isWifiEnabled()) {
            wfCol = (WiFi.status() == WL_CONNECTED) ? 0x07E0 : 0x07FF;
        }
        int16_t wx = originX + 118, wy = originY + 14;
        target.fillCircle(wx, wy, 1, wfCol);
        target.drawLine(wx - 3, wy - 3, wx, wy - 5, wfCol);
        target.drawLine(wx, wy - 5, wx + 3, wy - 3, wfCol);
        target.drawLine(wx - 5, wy - 6, wx, wy - 9, wfCol);
        target.drawLine(wx, wy - 9, wx + 5, wy - 6, wfCol);

        target.setTextColor(STATUS_STORAGE_COLOR, STATUS_BG_COLOR);
        target.drawString(fsStr, originX + 132, originY + 2);

        drawBatteryGlyph(target, originX + 186, originY + 5, m_batteryPercent);
        target.setTextColor(STATUS_BATTERY_COLOR, STATUS_BG_COLOR);
        target.drawString(batBuf, originX + 202, originY + 2);
    }
}

void StatusBar::drawBatteryGlyph(TFT_eSPI& target, int16_t x, int16_t y, uint8_t percent) {
    // Outer body: 11x10 outline
    target.drawRect(x, y, 11, 10, TFT_WHITE);
    // Positive terminal nub: 2x4 on right
    target.fillRect(x + 11, y + 3, 2, 4, TFT_WHITE);

    // Fill level: 7px max width
    uint8_t fillW = (percent * 7) / 100;
    if (fillW > 7) fillW = 7;

    uint16_t fillColor = (percent > 20) ? STATUS_BATTERY_COLOR : TFT_RED;
    if (fillW > 0) {
        target.fillRect(x + 2, y + 2, fillW, 6, fillColor);
    }
}

void StatusBar::setClock(const char* clockStr) {
    if (clockStr != nullptr) {
        strncpy(m_clock, clockStr, sizeof(m_clock) - 1);
        m_clock[sizeof(m_clock) - 1] = '\0';
        m_customClockPinned = true;
        m_dirty = true;
    }
}

void StatusBar::setHeapKb(uint32_t heapKb) {
    if (m_heapKb != heapKb) {
        m_heapKb = heapKb;
        m_dirty = true;
    }
}

void StatusBar::setSDMounted(bool mounted) {
    if (m_sdMounted != mounted) {
        m_sdMounted = mounted;
        m_dirty = true;
    }
}

void StatusBar::setBatteryPercent(uint8_t percent) {
    uint8_t clamped = (percent > 100) ? 100 : percent;
    if (m_batteryPercent != clamped) {
        m_batteryPercent = clamped;
        m_dirty = true;
    }
}

} // namespace ui
