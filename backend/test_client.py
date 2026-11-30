"""
End-to-End Test Script for the ESP32 Voice & Vision Assistant Backend.
Tests:
  1. Synthetic image generation with printed text + Free Local OCR (RapidOCR)
  2. Free Local TTS -> WAV generation + Free Local STT (Faster-Whisper / SpeechRecognition)
  3. Voice-Only Query to OpenRouter (google/gemma-4-31b-it:free)
  4. Image + Voice + OCR Query to OpenRouter (google/gemma-4-31b-it:free)
"""
import asyncio
import cv2
import numpy as np

from services.config import settings
from services.ocr_service import ocr_service
from services.tts_service import tts_service
from services.stt_service import stt_service
from services.router_service import router_service
from services.llm_service import llm_service


def make_test_ocr_image() -> bytes:
    """Create a synthetic camera frame with text simulating a medicine label / sign."""
    img = np.full((480, 800, 3), 245, dtype=np.uint8)
    cv2.rectangle(img, (30, 30), (770, 450), (40, 40, 40), 3)
    cv2.putText(img, "PARACETAMOL 500 MG TABLETS", (60, 130), cv2.FONT_HERSHEY_SIMPLEX, 1.2, (10, 10, 10), 3)
    cv2.putText(img, "DOSAGE: TAKE 1 TABLET EVERY 6 HOURS", (60, 230), cv2.FONT_HERSHEY_SIMPLEX, 0.95, (20, 20, 20), 2)
    cv2.putText(img, "EXPIRY DATE: NOV 2028", (60, 330), cv2.FONT_HERSHEY_SIMPLEX, 1.0, (0, 0, 160), 2)
    ok, buf = cv2.imencode(".jpg", img, [int(cv2.IMWRITE_JPEG_QUALITY), 92])
    assert ok
    return buf.tobytes()


async def run_verification():
    print("=" * 70)
    print("ESP32 VOICE & VISION ASSISTANT — 100% FREE STACK VERIFICATION")
    print("=" * 70)
    print(f"OpenRouter Model : {settings.OPENROUTER_MODEL}")
    print(f"API Key Loaded   : {'Yes (' + settings.OPENROUTER_API_KEY[:14] + '...)' if settings.OPENROUTER_API_KEY else 'No'}")

    # 1. Test Free TTS + Free STT Roundtrip
    sample_question = "Read this medicine label and tell me the dosage."
    print(f"\n[1/4] Generating test speech WAV via Free TTS for: '{sample_question}'...")
    wav_bytes = await tts_service.synthesize_wav(sample_question)
    print(f"      Generated WAV size: {len(wav_bytes)} bytes (16kHz 16-bit Mono)")

    print("\n[2/4] Transcribing WAV via Free STT...")
    stt_res = stt_service.transcribe(wav_bytes)
    print(f"      STT Engine    : {stt_res['engine']}")
    print(f"      STT Transcript: '{stt_res['text']}'")

    # 2. Test Free Local OCR
    print("\n[3/4] Running Free Local OCR on synthetic ESP32 camera frame...")
    img_bytes = make_test_ocr_image()
    ocr_res = ocr_service.extract_text(img_bytes)
    print(f"      OCR Engine    : {ocr_res['engine']}")
    print(f"      OCR Extracted :\n{ocr_res['full_text']}")

    # 3. Test Voice-Only Query via OpenRouter (google/gemma-4-31b-it:free)
    print("\n[4a/4] Testing Mode A: Voice-Only Query via OpenRouter...")
    voice_q = "What is an ESP32 microcontroller in two short sentences?"
    route_a = router_service.classify(voice_q, has_image=False, explicit_mode="voice")
    llm_a = await llm_service.generate_response(user_query=voice_q, mode=route_a["mode"])
    print(f"      Router Mode   : {route_a['mode']}")
    print(f"      Gemma 4 Reply : {llm_a['reply']}")

    # 4. Test Image + Voice + OCR Query via OpenRouter (google/gemma-4-31b-it:free)
    print("\n[4b/4] Testing Mode B: Image + Voice + OCR Query via OpenRouter...")
    vision_q = stt_res["text"] or sample_question
    route_b = router_service.classify(vision_q, has_image=True, explicit_mode="auto")
    llm_b = await llm_service.generate_response(
        user_query=vision_q,
        mode=route_b["mode"],
        image_bytes=img_bytes,
        ocr_text=ocr_res["full_text"],
    )
    print(f"      Router Mode   : {route_b['mode']} (Multimodal={llm_b.get('multimodal')})")
    print(f"      Gemma 4 Reply : {llm_b['reply']}")
    print("=" * 70)


if __name__ == "__main__":
    asyncio.run(run_verification())
