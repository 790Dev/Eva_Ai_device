# ESP32 Multimodal Voice & Vision Assistant (100% Free Stack)

An end-to-end hardware + software project combining an **ESP32 (Camera + I2S Microphone + I2S Speaker)** with a **100% free Python FastAPI Backend** that performs:
- **Free Speech-to-Text (STT):** Local `faster-whisper` (`int8` CPU) + free `SpeechRecognition` fallback (zero API keys).
- **Dual Query Routing:** Supports both **Voice-Only Queries** and **Image + Voice + OCR Queries**.
- **Free Local OCR:** `OpenCV` contrast enhancement + `RapidOCR` (ONNX PaddleOCR) to read printed text, labels, medicine bottles, signs, receipts, and books (zero API keys).
- **Free Multimodal LLM:** OpenRouter configured with `google/gemma-4-31b-it:free` in [backend/.env](file:///f:/New%20folder%20(3)/backend/.env).
- **Free Text-to-Speech (TTS):** Microsoft Edge Neural TTS (`edge-tts`) + offline `pyttsx3` fallback outputting `16kHz 16-bit Mono PCM` audio streamed directly to the ESP32 speaker (zero API keys).

---

## 1. Project Structure

- [backend/.env](file:///f:/New%20folder%20(3)/backend/.env) — Configured with your OpenRouter API key and `google/gemma-4-31b-it:free`
- [backend/main.py](file:///f:/New%20folder%20(3)/backend/main.py) — FastAPI server exposing `POST /api/query` and `GET /health`
- [backend/services/stt_service.py](file:///f:/New%20folder%20(3)/backend/services/stt_service.py) — Free Speech-to-Text engine
- [backend/services/ocr_service.py](file:///f:/New%20folder%20(3)/backend/services/ocr_service.py) — OpenCV CLAHE enhancement + Free RapidOCR text extraction
- [backend/services/router_service.py](file:///f:/New%20folder%20(3)/backend/services/router_service.py) — Intent classifier (`voice_only` vs. `vision_ocr` vs. `vision_scene`)
- [backend/services/llm_service.py](file:///f:/New%20folder%20(3)/backend/services/llm_service.py) — OpenRouter client (`google/gemma-4-31b-it:free`)
- [backend/services/tts_service.py](file:///f:/New%20folder%20(3)/backend/services/tts_service.py) — Free TTS synthesizer & 16kHz 16-bit Mono PCM streamer
- [backend/test_client.py](file:///f:/New%20folder%20(3)/backend/test_client.py) — Self-contained verification script to test TTS, STT, OCR, and OpenRouter on your PC
- [firmware/platformio.ini](file:///f:/New%20folder%20(3)/firmware/platformio.ini) — PlatformIO config for `ESP32-S3-CAM` and `AI-Thinker ESP32-CAM`
- [firmware/src/config.h](file:///f:/New%20folder%20(3)/firmware/src/config.h) — Wi-Fi credentials, Backend IP, and GPIO Pin Map
- [firmware/src/camera_hal.cpp](file:///f:/New%20folder%20(3)/firmware/src/camera_hal.cpp) — OV2640 high-sharpness SXGA JPEG capture
- [firmware/src/audio_hal.cpp](file:///f:/New%20folder%20(3)/firmware/src/audio_hal.cpp) — I2S0 `INMP441` Mic recorder (to PSRAM WAV) & I2S1 `MAX98357A` Speaker player
- [firmware/src/net_client.cpp](file:///f:/New%20folder%20(3)/firmware/src/net_client.cpp) — Multipart HTTP uploader & real-time chunked PCM audio player
- [firmware/src/main.cpp](file:///f:/New%20folder%20(3)/firmware/src/main.cpp) — Dual-button state machine (Voice-Only button & Image+Voice+OCR button)

---

## 2. Quick Start (Backend Server)

```powershell
cd "f:\New folder (3)\backend"
pip install -r requirements.txt

# 1. Run the PC self-test (tests Free TTS -> Free STT -> Free OCR -> OpenRouter Gemma 4)
python test_client.py

# 2. Start the FastAPI server for the ESP32
python main.py
```

---

## 3. Quick Start (ESP32 Firmware)

1. Open [firmware/src/config.h](file:///f:/New%20folder%20(3)/firmware/src/config.h) and set:
   - `WIFI_SSID` and `WIFI_PASSWORD`
   - `BACKEND_HOST` to your PC's local Wi-Fi IPv4 address (run `ipconfig` on Windows to check).
2. Build and upload using PlatformIO (`pio run -t upload -t monitor`).
3. **Usage:**
   - **Hold `BTN_VOICE_PIN` (GPIO 1):** Ask any voice-only question into the mic, release to hear the spoken answer from the speaker.
   - **Hold `BTN_VISION_PIN` (GPIO 2):** Snaps a camera image + records your voice question, runs OCR + Vision LLM, and speaks the answer through the speaker.
