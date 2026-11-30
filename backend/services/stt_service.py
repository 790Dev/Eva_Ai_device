import logging
import tempfile
import os
import re
from typing import Optional
import httpx

from services.config import settings

logger = logging.getLogger("esp32_assistant.stt")

SUPPORTED_LANG_MAP = {
    "auto": "indic-auto",
    "indic-auto": "indic-auto",
    "en": "en-IN",
    "en-in": "en-IN",
    "en-us": "en-IN",
    "hi": "hi-IN",
    "hi-in": "hi-IN",
    "pa": "pa-IN",
    "pa-in": "pa-IN",
}


def detect_script_language(text: str, default_lang: str = "en-IN") -> str:
    """
    Detect whether text contains Gurmukhi (Punjabi -> pa-IN),
    Devanagari (Hindi -> hi-IN), or Latin (English -> en-IN).
    """
    if not text:
        return default_lang if default_lang in ("en-IN", "hi-IN", "pa-IN") else "en-IN"
    if re.search(r"[\u0A00-\u0A7F]", text):
        return "pa-IN"
    if re.search(r"[\u0900-\u097F]", text):
        return "hi-IN"
    return default_lang if default_lang in ("en-IN", "hi-IN", "pa-IN") else "en-IN"


class STTService:
    """
    Low-Latency Multilingual Speech-to-Text Service for English (`en-IN`), Hindi (`hi-IN`), and Punjabi (`pa-IN`).
    Uses a persistent httpx connection pool to Gnani.ai Vachana Prisma v3.0 (`POST https://api.vachana.ai/stt/v3`).
    """

    def __init__(self) -> None:
        self._client = httpx.Client(
            timeout=15.0,
            limits=httpx.Limits(max_keepalive_connections=5, max_connections=10),
        )

    def transcribe(self, audio_bytes: bytes, language: Optional[str] = None) -> dict:
        if not audio_bytes or len(audio_bytes) < 100:
            return {"text": "", "engine": "none", "language": "en-IN"}

        req_lang = SUPPORTED_LANG_MAP.get((language or "indic-auto").strip().lower(), "indic-auto")

        # 1. Primary: Gnani.ai Vachana STT (`prisma-v3.0`) via persistent connection pool
        if settings.GNANI_API_KEY:
            try:
                resp = self._client.post(
                    f"{settings.GNANI_BASE_URL}/stt/v3",
                    headers={"X-API-Key-ID": settings.GNANI_API_KEY},
                    files={"audio_file": ("query.wav", audio_bytes, "audio/wav")},
                    data={
                        "model": settings.GNANI_STT_MODEL,
                        "language_code": req_lang,
                    },
                )
                if resp.status_code == 200:
                    data = resp.json()
                    transcript = (data.get("transcript") or "").strip()
                    detected_lang = data.get("detected_language_code") or (
                        req_lang if req_lang != "indic-auto" else "en-IN"
                    )
                    if detected_lang not in ("en-IN", "hi-IN", "pa-IN"):
                        detected_lang = detect_script_language(transcript, "en-IN")
                    if transcript:
                        return {
                            "text": transcript,
                            "engine": f"gnani({settings.GNANI_STT_MODEL})",
                            "language": detected_lang,
                        }
                else:
                    logger.warning(f"Gnani STT returned {resp.status_code}: {resp.text[:200]}")
            except Exception as exc:
                logger.warning(f"Gnani STT request error ({exc}); falling back to Google Free STT...")

        # 2. Fallback: Free SpeechRecognition (Google Web Speech API)
        fallback_lang = req_lang if req_lang in ("en-IN", "hi-IN", "pa-IN") else "en-IN"
        with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as tmp:
            tmp.write(audio_bytes)
            tmp_path = tmp.name

        try:
            import speech_recognition as sr

            recognizer = sr.Recognizer()
            with sr.AudioFile(tmp_path) as source:
                audio_data = recognizer.record(source)
            text = recognizer.recognize_google(audio_data, language=fallback_lang)
            return {
                "text": text.strip(),
                "engine": "google_free_stt",
                "language": fallback_lang,
            }
        except Exception as exc:
            logger.warning(f"Fallback STT could not transcribe audio: {exc}")
            return {"text": "", "engine": "no_speech_detected", "language": fallback_lang}
        finally:
            if os.path.exists(tmp_path):
                try:
                    os.remove(tmp_path)
                except OSError:
                    pass


stt_service = STTService()
