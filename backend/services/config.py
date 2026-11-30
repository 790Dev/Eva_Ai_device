import os
from pathlib import Path
from dotenv import load_dotenv

BASE_DIR = Path(__file__).resolve().parent.parent
load_dotenv(BASE_DIR / ".env")


class Settings:
    OPENROUTER_API_KEY: str = os.getenv("OPENROUTER_API_KEY", "").strip()
    OPENROUTER_MODEL: str = os.getenv("OPENROUTER_MODEL", "google/gemma-4-31b-it:free").strip()
    OPENROUTER_BASE_URL: str = os.getenv("OPENROUTER_BASE_URL", "https://openrouter.ai/api/v1").strip()

    # Gnani.ai Vachana API Settings (STT + TTS)
    GNANI_API_KEY: str = os.getenv("GNANI_API_KEY", "").strip()
    GNANI_BASE_URL: str = os.getenv("GNANI_BASE_URL", "https://api.vachana.ai").strip().rstrip("/")
    GNANI_STT_MODEL: str = os.getenv("GNANI_STT_MODEL", "prisma-v3.0").strip()
    GNANI_STT_LANG: str = os.getenv("GNANI_STT_LANG", "indic-auto").strip()
    GNANI_TTS_MODEL: str = os.getenv("GNANI_TTS_MODEL", "timbre-v2.5").strip()
    GNANI_TTS_VOICE: str = os.getenv("GNANI_TTS_VOICE", "Nalini").strip()
    GNANI_TTS_LANG: str = os.getenv("GNANI_TTS_LANG", "en-IN").strip()

    # Fallback STT settings
    STT_MODEL_SIZE: str = os.getenv("STT_MODEL_SIZE", "base").strip()
    STT_DEVICE: str = os.getenv("STT_DEVICE", "cpu").strip()
    STT_COMPUTE_TYPE: str = os.getenv("STT_COMPUTE_TYPE", "int8").strip()

    # Fallback TTS settings
    TTS_VOICE: str = os.getenv("TTS_VOICE", "en-US-AriaNeural").strip()
    TTS_SAMPLE_RATE: int = int(os.getenv("TTS_SAMPLE_RATE", "16000"))

    # Server
    HOST: str = os.getenv("HOST", "0.0.0.0")
    PORT: int = int(os.getenv("PORT", "8000"))


settings = Settings()
