#include "ft8_tx.h"
#include "ft8/message.h"
// #include "ft8/encode.h"
#include "ft8/encode.h"

// #include "ft8/constants.h"
#include "ft8/constants.h"
#include <time.h>
//#include "rx_att_pwm.h"
//#include "tx_bias_pwm.h"
#include "ui.h"
#include "configuration.h"
#include "ant_filters.h"
#include "ft8_types.h"
#include "qso_manager.h"
#include "ft8_freq_opt.h"
#include "qsostats.h"
#include "debug.h"

extern uint8_t audioVolume; // declared in main.cpp, used here to mute audio during TX
extern bool transmitting; // declared in main.cpp, used here to track if we are currently transmitting
extern AntennaFilters *antFilters; // declared in main.cpp, used here to control TX/RX relay and antenna filters
extern QSOManager qsoManager; // declared in wifi_config.cpp, used here to manage QSOs and generate replies
extern FT8FreqOptimizer ft8FreqOptimizer; // declared in main.cpp
extern QSOStats qsoStats; // declared in wifi_config.cpp

std::vector<FT8_TX::TxJob> txJobs;
uint32_t nextJobId = 1;


FT8_TX::FT8_TX(SI5351 &clock) : si5351(clock) {

    // pinMode(GPIO_TX, OUTPUT);
    // digitalWrite(GPIO_TX, LOW); // Start in RX mode (relay de-energized
    
}

void FT8_TX::begin() {
    //baseFreq = baseFreqHz;
    txQueue = xQueueCreate(8, sizeof(TxRequest)); // Queue for TX requests, can hold up to 8 requests

    xTaskCreatePinnedToCore(
        taskEntry,
        "FT8_TX",
        4096,
        this,
        1,
        nullptr,
        1
    );
}

// ---------------- ENCODE MESSAGE ----------------
bool FT8_TX::encodeMessage(const char *msg) {
    ftx_message_t m;
    if (ftx_message_encode(&m, nullptr, msg) != FTX_MESSAGE_RC_OK)
        return false;

    ft8_encode(m.payload, symbols);
    return true;
}

// ----------------- SLOT PARITY CALCULATION ----------------
uint8_t getSlotParity(struct tm &t) {
    return ((t.tm_sec / 15) % 2); // 0 even, 1 odd
}

uint8_t getSlotParity(uint32_t seconds) {
    return ((seconds / 15) % 2); // 0 even, 1 odd
}

inline int64_t getNowMs();

// ---------------- REQUEST TX ----------------
bool FT8_TX::requestTransmission(uint32_t baseFreqHz, const char *msg, Ft8MsgType msgType, uint8_t parity, uint32_t qso_id) {

    TxRequest req;

    if (!encodeMessage(msg)) return false;

    req.baseFreq = baseFreqHz;
    req.qso_id = qso_id;
    strlcpy(req.message, msg, sizeof(req.message));

    req.parity = parity;   // ⭐ store desired slot
    req.msgType = msgType; // ⭐ store message type
    //txRequested = true;
    if(xQueueSend(txQueue, &req, 0) != pdTRUE) {
        Serial.println("Failed to enqueue TX request");
        return false;
    }

    return true;
}

// ---------------- CONTINUOUS TX (FOR TESTING) ----------------
bool FT8_TX::startContinuousTransmission(uint32_t baseFreqHz, const char *msg) {
    if (txContinuous) return false; // Already in continuous mode
    if (!encodeMessage(msg)) return false;  


    txContinuous = true;
    transmitting = true; // Set transmitting flag to true to indicate we are now in a TX session
    Serial.printf("Started continuous transmission at %u Hz\r\n", baseFreqHz);

    si5351.setupPllForTx(baseFreqHz); // Pre-configure PLL for the base frequency to speed up the first tone generation
    si5351.setDriveStrength(ui_get_sidrive()); // Set drive strength from UI setting
    //setRxAttFromUi(0);  // Set RX attenuation to maximum (0V to the Mosfet Gate)
    //setTxBiasFromUi(ui_get_tx_bias());  // Set TX bias at 1V to the Mosfet Gate) during tuning and RX to protect the PA   
    audioVolume = 0; // Mute audio during TX    
    // digitalWrite(GPIO_TX, HIGH); // Set relay to TX mode (energize)
    antFilters->setTx(); // Set relay for RX/TX switching to TX
    si5351.oe(0b00000111);  // Enable CLK0, CLK1, CLK2
    return true;
}
// Stop continuous transmission mode
bool FT8_TX::stopContinuousTransmission() {
    if (!txContinuous) return false; // Not in continuous mode

    txContinuous = false;
    transmitting = false; // Clear transmitting flag
    Serial.printf("Stopped continuous transmission \r\n");    
    si5351.oe(0b00000011);  // Enable CLK0, CLK1. Disable CLK2
    antFilters->setRx(); // Set relay for RX/TX switching to RX
    //setRxAttFromUi(ui_get_att_rf());  // Restore RX attenuation from UI
    //setTxBiasFromUi(TX_BIAS_FOR_RX);  // Restore TX bias from UI at a good level for RX (1V to the Mosfet Gate)
    audioVolume = ui_get_volume(); // Restore audio volume from UI    
    //digitalWrite(GPIO_TX, LOW); // Set relay to RX mode (de-energize)
    return true;
}

uint8_t FT8_TX::getRetriesforQso(int qso_id) {
    for (auto &j : txJobs) {
        if (j.qso_id == qso_id) {
            return j.retryCount;
        }
    }
    return 0;
}

// get the next pending job for a given QSO (that is not cancelled and has the earliest target slot)
FT8_TX::TxJob * FT8_TX::getNextPendingJob(int qso_id) {
    // QSO * q = & qsoManager.qso_list[qso_id];
    QSO * q = qsoManager.getQsoById(qso_id);
    for (auto &j : txJobs) {
        //Serial.printf("Examining job id=%u QSO id=%d\r\n", j.id, qso_id);
        if (j.qso_id == qso_id  && j.cancelled == false) { 
            return &j;
            // Serial.printf("Cancelled job id=%u QSO=%d\r\n", j.id, qso_id);
        }
    }
    return nullptr;
}

void FT8_TX::cancelJobsForQso(int qso_id) {
    // Serial.printf("Cancelling jobs for QSO %d\r\n", qso_id);
    QSO * q = & qsoManager.qso_list[qso_id];
    for (auto &j : txJobs) {
        //Serial.printf("Examining job id=%u QSO id=%d\r\n", j.id, qso_id);
        if (j.qso_id == qso_id  ) { // Only cancel jobs that are for the same QSO and have a message type less than or equal to the current message type (to avoid cancelling newer jobs that may have been created after this message was sent)
            j.cancelled = true;
            // Serial.printf("Cancelled job id=%u QSO=%d\r\n", j.id, qso_id);
        }
    }
}

FT8_TX::TxJob FT8_TX::makeJobFromRequest(const TxRequest& req, int64_t absoluteSlot) {

    TxJob job;

    job.id = nextJobId++;
    job.qso_id = req.qso_id;
    job.baseFreq = req.baseFreq;
    job.retryCount = 0;
    job.transmitting = false; // Initialize transmitting flag to false
    strlcpy(job.message, req.message, sizeof(job.message));
    job.msgType = req.msgType; // ⭐ store message type

    job.cancelled = false;

    // A reply selected immediately after a UTC boundary can still use that
    // active slot: RF begins at slot + 0.500 s.  Slot parity deliberately
    // remains based on the unshifted 15-second slot number.
    const int64_t now_ms = getNowMs();
    const int64_t ms_into_slot = now_ms - absoluteSlot * 15000LL;
    if (ms_into_slot >= 0 && ms_into_slot <= 450 &&
        (req.parity == 255 || req.parity == (absoluteSlot & 1LL))) {
        job.targetSlot = absoluteSlot;
        job.parity = req.parity == 255 ? (absoluteSlot & 1LL) : req.parity;
        return job;
    }

    switch (req.parity)
    {
    case 0: // even slot
        // job.targetSlot = (absoluteSlot & ~1LL) + 2; // next even slot    
        job.targetSlot =  (absoluteSlot & 1LL) ? absoluteSlot + 1 : absoluteSlot + 2; // next even slot
        job.parity = 0; // mark as even parity
        break;
    
    case 1: // odd slot   
        // job.targetSlot = (absoluteSlot | 1LL) + 2; // next odd slot
        job.targetSlot =  (absoluteSlot & 1LL) ? absoluteSlot + 2 : absoluteSlot + 1; // next odd slot
        job.parity = 1; // mark as odd parity
        break;

    default:
        job.targetSlot = absoluteSlot + 1; // default to next slot without parity constraint
        job.parity = job.targetSlot & 1; // mark as no parity constraint
        break;
    }

    return job;
}

inline int64_t getNowMs() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

// ---------------- TASK ENTRY ----------------
void FT8_TX::taskEntry(void *param) {
    static_cast<FT8_TX *>(param)->taskLoop();
}

const uint32_t symbolPeriodUs = 160000;
static constexpr int64_t kFt8SlotMs = 15000LL;
static constexpr int64_t kFt8TxStartOffsetMs = 500LL;

void FT8_TX::taskLoop() {

    while (true) {
        
        // --------------------------------------------------------
        // 1) Drain queue → create jobs
        // --------------------------------------------------------
        TxRequest req;
        while (xQueueReceive(txQueue, &req, 0) == pdTRUE) {

            int64_t nowSlot = getNowMs() / 15000LL;
            TxJob job = makeJobFromRequest(req, nowSlot);

            txJobs.push_back(job);

            Serial.printf("[FT8] queued job id=%u QSO=%u parity=%d: %s\r\n",
                        job.id, job.qso_id, job.parity, job.message);
        }

        // --------------------------------------------------------
        // 2) Compute timing
        // --------------------------------------------------------
        int64_t nowMs = getNowMs();
        const int64_t slot = nowMs / kFt8SlotMs;
        const int64_t txSlot = slot + 1;
        const int64_t slotBoundaryMs = txSlot * kFt8SlotMs;

        // Wake just before the boundary, then retain txSlot while crossing it.
        // Recomputing "next slot" after the boundary would otherwise skip the
        // decision phase completely and defer it by another 15 seconds.
        const int64_t wakeTime = slotBoundaryMs - 2;

        if (getNowMs() < wakeTime) {
            vTaskDelay(1);
            continue;
        }

        while (getNowMs() < slotBoundaryMs) {
            taskYIELD();
        }
        
        if(ui_get_ft8_offset_enabled()) {
            // get the calculated ft8 offset
            uint16_t bestFt8Offset = 
                ft8FreqOptimizer.best_freq(ui_get_vfo_freq(), false, false);
            // Serial.printf("[FT8] applying best frequency offset of %d Hz\r\n", bestFt8Offset);
            setFt8Offset(bestFt8Offset); // save it to the UI state so it can be displayed and used for the next transmissions
        }   

        // A CQ/direct decode can arrive right up to the slot boundary. Queue
        // its reply before selecting a job for this slot, then drain it below.
        queueAutoReplyIfIdle();
        while (xQueueReceive(txQueue, &req, 0) == pdTRUE) {
            const int64_t nowSlot = getNowMs() / kFt8SlotMs;
            TxJob job = makeJobFromRequest(req, nowSlot);
            txJobs.push_back(job);
            Serial.printf("[FT8] queued job id=%u QSO=%u parity=%d: %s\r\n",
                          job.id, job.qso_id, job.parity, job.message);
        }

        // --------------------------------------------------------
        // 3) Select best job (eligible NOW)
        // --------------------------------------------------------
        TxJob* best = nullptr;
        const int64_t currentSlot = txSlot;

        for (auto &j : txJobs) {
            // Serial.printf("[FT8] examining job id=%u QSO=%u parity=%d targetSlot=%lld cancelled=%d: %s\r\n",
            //               j.id, j.qso_id, j.parity, j.targetSlot, j.cancelled, j.message);
            if (j.cancelled) continue;

            // not yet time → skip
            if (j.targetSlot > txSlot){
                // Serial.printf("[FT8] job id=%u not eligible yet (targetSlot=%lld currentSlot=%lld), skipping\r\n", j.id, j.targetSlot, currentSlot);
                continue;

            } 

            if (j.parity != 255 && (txSlot & 1) != j.parity) {
                continue;
            }

            if (!best || j.targetSlot < best->targetSlot) {
                best = &j;
            }
        }
        if(best)
            Serial.printf("[FT8] currentSlot=%lld selected job id=%u QSO=%u parity=%d targetSlot=%lld: %s\r\n",
                       currentSlot, best ? best->id : 0, best ? best->qso_id : 0, best ? best->parity : 255, best ? best->targetSlot : 0, best ? best->message : "N/A");
        // --------------------------------------------------------
        // 4) Enforce parity
        // --------------------------------------------------------
        // --------------------------------------------------------
        // 5) RF starts 500 ms after the UTC slot boundary.
        // --------------------------------------------------------
        int64_t targetTimeMs = txSlot * kFt8SlotMs + kFt8TxStartOffsetMs;

        // Prepare the synthesizer and relay during the 500 ms decision
        // window, but do not enable CLK2 (RF) until the absolute FT8 start.
        if (best) {
            best->baseFreq = ui_get_vfo_freq() + ui_get_ft8_offset();
            best->transmitting = true;
            transmitting = true;
            si5351.setupPllForTx(best->baseFreq);
            audioVolume = 0;
            antFilters->setTx();
        }

        while (true) {
            int64_t now = getNowMs();
            int64_t diff = targetTimeMs - now;

            if (diff <= 0) break;

            if (diff > 2) {
                taskYIELD();
            }
        }

        // --------------------------------------------------------
        // 6) TRANSMIT (if job exists)
        // --------------------------------------------------------
        if (best) {
            const int64_t startTime = esp_timer_get_time();
            si5351.oe(0b00000111);

            for (int i = 0; i < 79; i++) {

                uint64_t f = (uint64_t)best->baseFreq * 100ULL +
                             (uint64_t)symbols[i] * toneSpacing;

                si5351.freqb_fast(f);

                while (true) {
                    const int64_t now = esp_timer_get_time();
                    const int64_t target = startTime + (i + 1) * symbolPeriodUs;

                    if (now >= target) break;

                    if (target - now > 2000) {
                        vTaskDelay(1);
                    } else {
                        taskYIELD();
                    }
                }
            }

            // ----------------------------------------------------
            // End TX
            // ----------------------------------------------------
            best->transmitting = false; // Clear transmitting flag for UI purposes
            si5351.oe(0b00000011);
            //setRxAttFromUi(ui_get_att_rf());
            //setTxBiasFromUi(TX_BIAS_FOR_RX);

            transmitting = false;
            antFilters->setRx();
            audioVolume = ui_get_volume();

            // Serial.printf("[FT8] TX done job %u\r\n", best->id);

            // ----------------------------------------------------
            // 7) Post-TX: QSO + retry logic
            // ----------------------------------------------------
            time_t timestamp;
            time(&timestamp);

            QSOManager::TxPostResult txResult = qsoManager.onTxCompleted(
                best->qso_id,
                best->message,
                (uint32_t)timestamp,
                best->baseFreq);

            if (!txResult.ok) {
                Serial.printf("[FT8] post-TX update failed for job %u: %s\r\n",
                              best->id,
                              txResult.error ? txResult.error : "unknown error");
                best->cancelled = true;
                continue;
            }

            if (!txResult.qsoIdMatched) {
                Serial.printf("[FT8] Warning: QSO ID mismatch after TX. Expected %u, got %u\r\n",
                              best->qso_id,
                              txResult.qsoId);
            }

            // Retry logic
            if (txResult.qsoState == QSO_DONE) {

                best->cancelled = true;

            } else if (best->retryCount >= ui_get_ft8_max_retries()) {

                best->cancelled = true;
                Serial.printf("[FT8] retry job %u MAX_RETRIES (%d) reached\r\n", best->id, ui_get_ft8_max_retries());
            } else {

                best->retryCount++;

                int64_t nowSlot = getNowMs() / 15000LL;
                int64_t retrySlot = nowSlot + 3;

                if (best->parity != 255 && (retrySlot & 1) != best->parity) {
                    retrySlot++;
                }

                best->targetSlot = retrySlot;
                best->cancelled = false;

                // Serial.printf("[FT8] retry job %u nextSlot=%lld\r\n",
                //               best->id, retrySlot);
            }
        }
        else {
            // No TX this slot
            // Serial.printf("[FT8] idle slot\r\n");
        }

        // Keep the original post-slot auto-CQ opportunity as well.  A job
        // may have been pending at the boundary but become cancelled or
        // complete after this slot's TX handling; in that case the boundary
        // attempt above correctly deferred auto-CQ, while this pass can pick
        // the best remaining CQ for a later compatible slot.
        queueAutoReplyIfIdle();

    }
}

void FT8_TX::queueAutoReplyIfIdle()
{
        if (ui_get_ft8_mode() == FT8_MODE_AUTO_CALL) {
            bool pendingJobs = false;
            for (auto &q : qsoManager.qso_list) {
                TxJob * job = getNextPendingJob(q.qso_id); // check if there are pending jobs for this QSO to avoid replying to a CQ if we have already replied and are waiting for a response
                if (job) {
                    pendingJobs = true;
                }
            }
            if(! pendingJobs ) {
                // get the most scored CQ
                QSO * bestCQ = nullptr;
                float bestScore = -9999;
                uint32_t now_epoch = (uint32_t)time(nullptr);
                for (auto &q : qsoManager.qso_list) {
                    if (q.cq && !q.is_mine && q.state == QSO_CQ) {
                        float score = qsoStats.scoreCQ(q.call1, q.grid1, q.dxcc1, q.snr1, ui_get_vfo_freq(), now_epoch);
                        q.score1 = score;
                        //  Serial.printf("[FT8] To get best score, examining CQ from %s with score %.1f against bestScore %.1f\r\n", q.call1, score, bestScore);   
                        if (score > bestScore) {
                            bestCQ = &q;
                            bestScore = score;
                        }
                    }
                }
            
                if (bestCQ ) {
                    // generate a reply for it
                    String reply = String(bestCQ->call1) + " " + ui_get_mycall() + " " + ui_get_mygrid(); // TODO: generate proper report and consider using a different message type for the reply

                    if (reply.length() > 0) {
                        uint8_t parity = getSlotParity(bestCQ->lastHeard);
                        LOG_TX_ACTION("Auto-replying to CQ from %s with: %s parity=%d%s\r\n",
                            bestCQ->call1, reply.c_str(), !parity, log_color_reset());
                        requestTransmission(ui_get_vfo_freq() + ui_get_ft8_offset(), reply.c_str(), MSG_CALL, !parity, bestCQ->qso_id);
                    }
                }
            }
        }
}
