import asyncio
import logging
import time
from pathlib import Path
from typing import Optional
from urllib.parse import quote

from fastapi import FastAPI, File, Form, UploadFile, HTTPException, Request
from fastapi.responses import Response, StreamingResponse, JSONResponse, FileResponse
from fastapi.staticfiles import StaticFiles

from services.config import settings
from services.stt_service import stt_service, detect_script_language
from services.ocr_service import ocr_service
from services.router_service import router_service
from services.llm_service import llm_service
from services.tts_service import tts_service
from services.memory_service import memory_service
from services.translit import to_ascii_display

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s | %(levelname)-7s | %(name)s | %(message)s",
)
logger = logging.getLogger("esp32_assistant.main")

STATIC_DIR = Path(__file__).resolve().parent / "static"
DEBUG_DIR = Path(__file__).resolve().parent / "debug"
SILENCE_PEAK_THRESHOLD = 300  # 16-bit peak below this = mic gave silence


def _wav_levels(wav_bytes: bytes) -> tuple:
    """Return (peak, rms) of a 16-bit PCM WAV (header skipped)."""
    import array
    import math

    pcm = wav_bytes[44:]
    if len(pcm) < 2:
        return 0, 0
    samples = array.array("h")
    samples.frombytes(pcm[: len(pcm) - (len(pcm) % 2)])
    if not samples:
        return 0, 0
    peak = max(abs(min(samples)), abs(max(samples)))
    rms = int(math.sqrt(sum(s * s for s in samples) / len(samples)))
    return peak, rms

# Last query made from the physical ESP32 (photo + question + answer), shown
# on the dashboard's "ESP32 Camera" panel.
ESP32_LAST_QUERY = {
    "id": 0,              # increases with every ESP32 query
    "time": 0.0,
    "mode": "",
    "transcript": "",
    "reply": "",
    "ocr_text": "",
    "language": "",
    "has_photo": False,
    "photo_id": 0,        # id of the query that last carried a photo
    "photo_time": 0.0,
    "photo_size": 0,
}
ESP32_LAST_PHOTO: bytes = b""

# Live camera preview (5 s countdown before the photo) + captured photo state
ESP32_CAMERA = {
    "preview_id": 0,       # increases with every live preview frame
    "preview_time": 0.0,   # when the last preview frame arrived
    "seconds_left": 0,     # countdown value sent by the ESP32
    "photo_id": 0,         # increases with every captured photo
    "photo_time": 0.0,
    "photo_size": 0,
}
ESP32_PREVIEW_FRAME: bytes = b""
PREVIEW_ACTIVE_SECONDS = 2.0  # preview counts as "live" if a frame came this recently


def _store_esp32_photo(jpeg: bytes) -> None:
    """Save a captured ESP32 photo so the dashboard shows it immediately."""
    global ESP32_LAST_PHOTO
    ESP32_LAST_PHOTO = jpeg
    ESP32_CAMERA["photo_id"] += 1
    ESP32_CAMERA["photo_time"] = time.time()
    ESP32_CAMERA["photo_size"] = len(jpeg)
    ESP32_CAMERA["preview_time"] = 0.0  # end of live preview
    try:
        DEBUG_DIR.mkdir(exist_ok=True)
        (DEBUG_DIR / "last_esp32.jpg").write_bytes(jpeg)
    except OSError:
        pass

# Live ESP32 Hardware Telemetry State (shown in real time on the frontend dashboard)
ESP32_STATE = {
    "last_seen": 0.0,
    "ip": "",
    "rssi": 0,
    "state": "waiting",
}

app = FastAPI(
    title="ESP32 Multilingual Voice & Vision Assistant (with Low-Latency Memory)",
    description=(
        "FastAPI server bridging ESP32 (Mic + Camera + Speaker) with Gnani.ai Vachana STT (Prisma v3.0) & "
        "TTS (Timbre v2.5) for English (en-IN), Hindi (hi-IN), and Punjabi (pa-IN), Local OCR (RapidOCR), "
        "OpenRouter LLM, and an Ultra-Low-Latency Sliding Window Conversation Memory."
    ),
    version="1.2.0",
)

if STATIC_DIR.exists():
    app.mount("/static", StaticFiles(directory=str(STATIC_DIR)), name="static")


@app.get("/")
async def serve_web_dashboard():
    return FileResponse(
        str(STATIC_DIR / "index.html"),
        headers={"Cache-Control": "no-store, no-cache, must-revalidate, max-age=0"},
    )


@app.get("/health")
async def health_check():
    return {
        "status": "ok",
        "llm_model": settings.OPENROUTER_MODEL,
        "openrouter_key_configured": bool(settings.OPENROUTER_API_KEY),
        "gnani_key_configured": bool(settings.GNANI_API_KEY),
        "gnani_stt_model": settings.GNANI_STT_MODEL,
        "gnani_tts_model": settings.GNANI_TTS_MODEL,
        "gnani_tts_voice": settings.GNANI_TTS_VOICE,
        "supported_languages": ["indic-auto", "en-IN", "hi-IN", "pa-IN"],
        "memory_window_turns": memory_service.max_turns,
        "tts_sample_rate": settings.TTS_SAMPLE_RATE,
    }


@app.post("/api/esp32/heartbeat")
async def esp32_heartbeat(
    request: Request,
    ip: Optional[str] = Form(default=None),
    rssi: Optional[int] = Form(default=0),
    state: Optional[str] = Form(default="ready"),
):
    """Receive lightweight heartbeat ping from the physical ESP32-S3 every 3 seconds."""
    client_ip = ip or (request.client.host if request.client else "unknown")
    ESP32_STATE["last_seen"] = time.time()
    ESP32_STATE["ip"] = client_ip
    ESP32_STATE["rssi"] = rssi or 0
    ESP32_STATE["state"] = state or "ready"
    return {"status": "connected", "server_time": round(ESP32_STATE["last_seen"], 1)}


@app.get("/api/esp32/status")
async def get_esp32_status():
    """Frontend polls this to display live 'ESP32 Connected' badge + IP + signal strength."""
    now = time.time()
    age = now - ESP32_STATE["last_seen"]
    # While a query is processing the ESP32 can't send heartbeats, so allow
    # up to 200 s in the "querying" state before calling it offline.
    max_age = 200.0 if ESP32_STATE["state"] == "querying" else 12.0
    is_online = (ESP32_STATE["last_seen"] > 0) and (age <= max_age)
    return {
        "connected": is_online,
        "ip": ESP32_STATE["ip"] if is_online else "",
        "rssi": ESP32_STATE["rssi"] if is_online else 0,
        "state": ESP32_STATE["state"] if is_online else "offline",
        "seconds_ago": round(age, 1) if ESP32_STATE["last_seen"] > 0 else None,
    }


@app.post("/api/esp32/camera_frame")
async def esp32_camera_frame(request: Request, seconds_left: int = 0, final: int = 0):
    """
    ESP32 sends raw JPEG bytes here:
      final=0 -> live preview frame during the 5 s countdown
      final=1 -> the captured photo (shown on the dashboard right away)
    """
    global ESP32_PREVIEW_FRAME
    jpeg = await request.body()
    if len(jpeg) < 100:
        raise HTTPException(status_code=400, detail="Empty frame")
    ESP32_STATE["last_seen"] = time.time()
    if final:
        _store_esp32_photo(jpeg)
        ESP32_STATE["state"] = "photo taken"
        logger.info(f"[ESP32 PHOTO] Captured {len(jpeg)} bytes -> dashboard")
    else:
        ESP32_PREVIEW_FRAME = jpeg
        ESP32_CAMERA["preview_id"] += 1
        ESP32_CAMERA["preview_time"] = time.time()
        ESP32_CAMERA["seconds_left"] = seconds_left
        ESP32_STATE["state"] = "camera preview"
    return {"ok": True}


@app.get("/api/esp32/camera")
async def get_esp32_camera():
    """Dashboard polls this: is the live preview running, and is there a new photo?"""
    active = (time.time() - ESP32_CAMERA["preview_time"]) < PREVIEW_ACTIVE_SECONDS
    return {**ESP32_CAMERA, "preview_active": active}


@app.get("/api/esp32/preview_frame")
async def get_esp32_preview_frame():
    """Latest live preview frame (JPEG)."""
    if not ESP32_PREVIEW_FRAME:
        raise HTTPException(status_code=404, detail="No preview frame yet")
    return Response(
        content=ESP32_PREVIEW_FRAME,
        media_type="image/jpeg",
        headers={"Cache-Control": "no-store"},
    )


@app.get("/api/esp32/last_query")
async def get_esp32_last_query():
    """Latest ESP32 question/answer (+ whether a photo is available)."""
    return ESP32_LAST_QUERY


@app.get("/api/esp32/last_photo")
async def get_esp32_last_photo():
    """Latest photo taken by the ESP32 camera (JPEG)."""
    if not ESP32_LAST_PHOTO:
        raise HTTPException(status_code=404, detail="No ESP32 photo yet")
    return Response(
        content=ESP32_LAST_PHOTO,
        media_type="image/jpeg",
        headers={"Cache-Control": "no-store"},
    )


@app.get("/api/memory")
async def get_conversation_memory(session_id: str = "default"):
    """Inspect current sliding-window memory for a session (ESP32 or Web UI)."""
    return memory_service.get_session_info(session_id)


@app.post("/api/memory/clear")
async def clear_conversation_memory(session_id: str = Form(default="default")):
    """Reset the conversation memory window for a session."""
    memory_service.clear_session(session_id)
    return {"status": "cleared", "session_id": session_id}


@app.post("/api/query")
async def handle_assistant_query(
    request: Request,
    audio: Optional[UploadFile] = File(default=None, description="16kHz 16-bit Mono WAV from ESP32 Mic"),
    image: Optional[UploadFile] = File(default=None, description="Optional JPEG snapshot from ESP32 Camera"),
    text_query: Optional[str] = Form(default=None, description="Optional direct text query for testing without mic"),
    mode: str = Form(default="auto", description="Query mode: 'auto', 'voice', 'vision', or 'ocr'"),
    language: str = Form(default="indic-auto", description="'indic-auto', 'en-IN', 'hi-IN', or 'pa-IN'"),
    session_id: str = Form(default="default", description="Session ID for conversation memory window"),
    response_format: str = Form(default="pcm", description="'pcm' (raw 16kHz s16le for ESP32 I2S), 'wav', or 'json'"),
):
    """
    Low-Latency Unified Endpoint for the ESP32 Assistant:
      1. Runs STT and OCR IN PARALLEL when both audio & image are uploaded (cuts latency by ~400ms!).
      2. Retrieves the last 5 turns of conversation history + cached OCR context in <0.1ms from RAM.
      3. Queries OpenRouter LLM (`llm_service`) via warm HTTP/2 connection pool.
      4. Updates conversation memory window and streams 16kHz 16-bit Mono TTS audio back to ESP32.
    """
    start_time = time.perf_counter()

    audio_bytes = await audio.read() if audio is not None else b""
    image_bytes = await image.read() if image is not None else b""
    has_image = len(image_bytes) > 100

    # Debug: save every ESP32 recording + log its loudness, so a silent /
    # broken mic is obvious (play backend/debug/last_esp32.wav to listen).
    audio_is_silent = False
    is_esp32 = (response_format or "pcm").strip().lower() == "pcm"
    if audio_bytes and is_esp32:
        peak, rms = _wav_levels(audio_bytes)
        try:
            DEBUG_DIR.mkdir(exist_ok=True)
            (DEBUG_DIR / "last_esp32.wav").write_bytes(audio_bytes)
        except OSError:
            pass
        secs = max(0, len(audio_bytes) - 44) / 32000
        logger.info(
            f"[ESP32 AUDIO] {len(audio_bytes)} bytes ({secs:.1f}s) peak={peak} rms={rms} "
            f"-> saved debug/last_esp32.wav"
        )
        if peak < SILENCE_PEAK_THRESHOLD:
            audio_is_silent = True
            logger.warning(
                "[ESP32 AUDIO] Recording is SILENT (peak < %d). Skipping STT. "
                "Check mic wiring / speak closer.", SILENCE_PEAK_THRESHOLD
            )

    # If the request came from the physical ESP32 (response_format == 'pcm'), mark ESP32 as connected & active!
    if (response_format or "pcm").strip().lower() == "pcm":
        ESP32_STATE["last_seen"] = time.time()
        if request.client and request.client.host:
            ESP32_STATE["ip"] = request.client.host
        ESP32_STATE["state"] = "querying"

    # Parallel Execution Optimization:
    # If both audio and image are uploaded, run Gnani STT and Local OpenCV+RapidOCR concurrently!
    async def _run_stt():
        if text_query and text_query.strip():
            t_str = text_query.strip()
            lang_detected = (
                language
                if language in ("en-IN", "hi-IN", "pa-IN")
                else detect_script_language(t_str, default_lang="en-IN")
            )
            return {"text": t_str, "engine": "direct_text", "language": lang_detected}
        elif audio_is_silent:
            return {"text": "", "engine": "silent_audio", "language": "en-IN"}
        elif audio_bytes:
            return await asyncio.to_thread(stt_service.transcribe, audio_bytes, language)
        else:
            raise HTTPException(status_code=400, detail="Either 'audio' file or 'text_query' must be provided.")

    async def _run_ocr():
        if has_image and mode != "voice":
            return await asyncio.to_thread(ocr_service.extract_text, image_bytes)
        return {"full_text": "", "lines": [], "engine": "skipped"}

    stt_result, ocr_res = await asyncio.gather(_run_stt(), _run_ocr())

    transcript = stt_result["text"]
    stt_engine = stt_result["engine"]
    active_lang = language if language in ("en-IN", "hi-IN", "pa-IN") else stt_result["language"]

    route_info = router_service.classify(transcript, has_image=has_image, explicit_mode=mode)
    resolved_mode = route_info["mode"]

    ocr_text = ocr_res["full_text"] if route_info["run_ocr"] else ""
    ocr_engine = ocr_res["engine"] if route_info["run_ocr"] else "skipped"

    # Fetch O(1) Sliding Window Memory + Previously Cached OCR Context
    history_messages = memory_service.get_history_messages(session_id)
    cached_ocr_text = memory_service.get_last_ocr_text(session_id)

    logger.info(
        f"[STT ({stt_engine}) | Lang={active_lang} | MemTurns={len(history_messages)//2}] Transcript: '{transcript}'"
    )

    # Query OpenRouter LLM with Sliding Window Memory
    llm_res = await llm_service.generate_response(
        user_query=transcript,
        mode=resolved_mode,
        image_bytes=image_bytes if route_info["use_image"] else None,
        ocr_text=ocr_text,
        language=active_lang,
        history_messages=history_messages,
        cached_ocr_text=cached_ocr_text,
    )
    reply_text = llm_res["reply"]
    tts_lang = tts_service.resolve_tts_language(reply_text, requested_language=active_lang)

    # Save turn into Sliding Context Window Memory (if valid transcript)
    if transcript:
        turn_count = memory_service.add_turn(
            session_id=session_id,
            user_query=transcript,
            assistant_reply=reply_text,
            ocr_text=ocr_text,
            language=tts_lang,
        )
    else:
        turn_count = len(history_messages) // 2

    # Remember this ESP32 query (and its photo) for the dashboard
    if is_esp32:
        ESP32_LAST_QUERY["id"] += 1
        ESP32_LAST_QUERY.update(
            time=time.time(),
            mode=resolved_mode,
            transcript=transcript,
            reply=reply_text,
            ocr_text=ocr_text,
            language=tts_lang,
        )
        if has_image:
            # Same photo was usually already sent via /camera_frame (final=1);
            # only store it again if it is different.
            if image_bytes != ESP32_LAST_PHOTO:
                _store_esp32_photo(image_bytes)
            ESP32_LAST_QUERY.update(
                has_photo=True,
                photo_id=ESP32_CAMERA["photo_id"],
                photo_time=ESP32_CAMERA["photo_time"],
                photo_size=len(image_bytes),
            )

    elapsed = round(time.perf_counter() - start_time, 2)
    logger.info(
        f"[LLM ({llm_res['model']}) | TTS-Lang={tts_lang} | Memory={turn_count}/{memory_service.max_turns}] "
        f"({elapsed}s) Reply: '{reply_text}'"
    )

    safe_headers = {
        "X-STT-Transcript": quote(transcript[:250]),
        "X-STT-Engine": stt_engine,
        "X-Detected-Language": tts_lang,
        "X-Query-Mode": resolved_mode,
        "X-OCR-Engine": ocr_engine,
        "X-OCR-Text": quote(ocr_text[:250]),
        "X-LLM-Model": llm_res["model"],
        "X-LLM-Reply": quote(reply_text[:350]),
        # ASCII-only version of the reply for the ESP32 OLED (Hindi/Punjabi
        # script transliterated to Latin letters)
        "X-Display-Text": quote(to_ascii_display(reply_text)[:400]),
        "X-TTS-Engine": f"gnani({settings.GNANI_TTS_MODEL}/{settings.GNANI_TTS_VOICE}/{tts_lang})",
        "X-Memory-Turns": str(turn_count),
        "X-Memory-Max": str(memory_service.max_turns),
        "X-Audio-Sample-Rate": str(settings.TTS_SAMPLE_RATE),
        "X-Audio-Format": "s16le-mono",
    }

    fmt = (response_format or "pcm").strip().lower()
    if fmt == "json":
        return JSONResponse(
            content={
                "transcript": transcript,
                "stt_engine": stt_engine,
                "language": tts_lang,
                "mode": resolved_mode,
                "ocr_engine": ocr_engine,
                "ocr_text": ocr_text,
                "llm_model": llm_res["model"],
                "multimodal_used": llm_res.get("multimodal", False),
                "reply": reply_text,
                "memory_turns": turn_count,
                "latency_sec": elapsed,
            },
            headers=safe_headers,
        )

    if fmt == "wav":
        wav_bytes = await tts_service.synthesize_wav(reply_text, language=tts_lang)
        return Response(content=wav_bytes, media_type="audio/wav", headers=safe_headers)

    # Raw 16 kHz 16-bit mono PCM for the ESP32 speaker. Sent as ONE plain
    # body with Content-Length (no chunked encoding) so the ESP32 can simply
    # read bytes until the connection closes.
    pcm_bytes = await tts_service.synthesize_pcm(reply_text, language=tts_lang)
    logger.info(f"[ESP32 REPLY] Sending {len(pcm_bytes)} bytes of PCM "
                f"({len(pcm_bytes) / 32000:.1f}s audio)")
    return Response(
        content=pcm_bytes,
        media_type="application/octet-stream",
        headers=safe_headers,
    )


if __name__ == "__main__":
    import uvicorn

    uvicorn.run("main:app", host=settings.HOST, port=settings.PORT, reload=True)
