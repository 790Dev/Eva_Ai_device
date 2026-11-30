import io
import logging
import struct
import tempfile
import os
import wave
from typing import AsyncGenerator, Optional
import httpx

from services.config import settings
from services.stt_service import detect_script_language

logger = logging.getLogger("esp32_assistant.tts")

EDGE_VOICE_BY_LANG = {
    "en-IN": "en-IN-NeerjaNeural",
    "hi-IN": "hi-IN-SwaraNeural",
    "pa-IN": "pa-IN-OjasNeural",
}


def create_wav_header(sample_rate: int, bits_per_sample: int, channels: int, data_size: int) -> bytes:
    """Create a standard 44-byte RIFF WAV header for ESP32 playback."""
    byte_rate = sample_rate * channels * (bits_per_sample // 8)
    block_align = channels * (bits_per_sample // 8)
    return struct.pack(
        "<4sI4s4sIHHIIHH4sI",
        b"RIFF",
        36 + data_size,
        b"WAVE",
        b"fmt ",
        16,
        1,
        channels,
        sample_rate,
        byte_rate,
        block_align,
        bits_per_sample,
        b"data",
        data_size,
    )


class TTSService:
    """
    Low-Latency Multilingual Text-to-Speech Service supporting English (`en-IN`), Hindi (`hi-IN`), and Punjabi (`pa-IN`).
    Uses a persistent httpx.AsyncClient connection pool to Gnani.ai Vachana Timbre (`timbre-v2.5`).
    """

    def __init__(self) -> None:
        self.sample_rate = settings.TTS_SAMPLE_RATE
        self._client: Optional[httpx.AsyncClient] = None

    def _get_client(self) -> httpx.AsyncClient:
        if self._client is None or self._client.is_closed:
            self._client = httpx.AsyncClient(
                timeout=18.0,
                limits=httpx.Limits(max_keepalive_connections=5, max_connections=10),
            )
        return self._client

    def resolve_tts_language(self, text: str, requested_language: Optional[str] = None) -> str:
        req = (requested_language or "").strip()
        if req not in ("en-IN", "hi-IN", "pa-IN"):
            req = settings.GNANI_TTS_LANG
        return detect_script_language(text, default_lang=req)

    async def synthesize_pcm(self, text: str, language: Optional[str] = None) -> bytes:
        clean_text = (text or "").strip()
        if not clean_text:
            clean_text = "I have no response."

        tts_lang = self.resolve_tts_language(clean_text, language)

        # 1. Primary: Gnani.ai Vachana Timbre TTS via persistent warm TCP/TLS connection
        if settings.GNANI_API_KEY:
            try:
                client = self._get_client()
                resp = await client.post(
                    f"{settings.GNANI_BASE_URL}/api/v1/tts/inference",
                    headers={
                        "X-API-Key-ID": settings.GNANI_API_KEY,
                        "Content-Type": "application/json",
                    },
                    json={
                        "text": clean_text,
                        "voice": settings.GNANI_TTS_VOICE,
                        "model": settings.GNANI_TTS_MODEL,
                        "language": tts_lang,
                        "speed": 1.0,
                        "audio_config": {
                            "sample_rate": self.sample_rate,
                            "encoding": "linear_pcm",
                            "container": "raw",
                        },
                    },
                )
                if resp.status_code == 200 and len(resp.content) > 100:
                    logger.info(
                        f"[TTS (gnani/{settings.GNANI_TTS_MODEL}/{settings.GNANI_TTS_VOICE}/{tts_lang})] "
                        f"Generated {len(resp.content)} bytes of 16kHz PCM."
                    )
                    return resp.content
                else:
                    logger.warning(f"Gnani TTS ({tts_lang}) returned {resp.status_code}: {resp.text[:200]}")
            except Exception as exc:
                logger.warning(f"Gnani TTS request error ({exc}); falling back to edge-tts...")

        # 2. Fallback: Free edge-tts
        try:
            import edge_tts

            edge_voice = EDGE_VOICE_BY_LANG.get(tts_lang, settings.TTS_VOICE)
            communicate = edge_tts.Communicate(clean_text, edge_voice)
            mp3_buffer = io.BytesIO()
            async for chunk in communicate.stream():
                if chunk["type"] == "audio":
                    mp3_buffer.write(chunk["data"])

            mp3_bytes = mp3_buffer.getvalue()
            if mp3_bytes:
                pcm_bytes = self._decode_audio_to_pcm16(mp3_bytes)
                if pcm_bytes:
                    return pcm_bytes
        except Exception as exc:
            logger.warning(f"edge-tts failed ({exc}); falling back to offline pyttsx3...")

        return self._synthesize_pyttsx3_pcm(clean_text)

    def _decode_audio_to_pcm16(self, encoded_bytes: bytes) -> bytes:
        import av

        container = av.open(io.BytesIO(encoded_bytes))
        resampler = av.AudioResampler(
            format="s16",
            layout="mono",
            rate=self.sample_rate,
        )
        pcm_out = bytearray()
        for frame in container.decode(audio=0):
            for r_frame in resampler.resample(frame):
                pcm_out.extend(bytes(r_frame.planes[0]))
        for r_frame in resampler.resample(None):
            pcm_out.extend(bytes(r_frame.planes[0]))
        return bytes(pcm_out)

    def _synthesize_pyttsx3_pcm(self, text: str) -> bytes:
        with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as tmp:
            tmp_path = tmp.name
        try:
            import pyttsx3

            engine = pyttsx3.init()
            engine.setProperty("rate", 165)
            engine.save_to_file(text, tmp_path)
            engine.runAndWait()
            with open(tmp_path, "rb") as f:
                wav_bytes = f.read()
            try:
                return self._decode_audio_to_pcm16(wav_bytes)
            except Exception:
                with wave.open(tmp_path, "rb") as wf:
                    return wf.readframes(wf.getnframes())
        except Exception as exc:
            logger.error(f"Offline pyttsx3 TTS also failed: {exc}")
            return b"\x00\x00" * (self.sample_rate // 4)
        finally:
            if os.path.exists(tmp_path):
                try:
                    os.remove(tmp_path)
                except OSError:
                    pass

    async def synthesize_wav(self, text: str, language: Optional[str] = None) -> bytes:
        pcm_data = await self.synthesize_pcm(text, language=language)
        header = create_wav_header(self.sample_rate, 16, 1, len(pcm_data))
        return header + pcm_data

    async def stream_pcm_chunks(
        self, text: str, language: Optional[str] = None, chunk_size: int = 2048
    ) -> AsyncGenerator[bytes, None]:
        pcm_data = await self.synthesize_pcm(text, language=language)
        for idx in range(0, len(pcm_data), chunk_size):
            yield pcm_data[idx : idx + chunk_size]


tts_service = TTSService()
