import base64
import logging
import time
from typing import Optional, Dict, Any, List
import httpx

from services.config import settings

logger = logging.getLogger("esp32_assistant.llm")

LANGUAGE_INSTRUCTIONS = {
    "en-IN": "Respond in clear, natural English.",
    "hi-IN": "Respond in natural conversational Hindi written in Devanagari script (हिन्दी).",
    "pa-IN": "Respond in natural conversational Punjabi written in Gurmukhi script (ਪੰਜਾਬੀ).",
}

BASE_SYSTEM_PROMPT = (
    "You are an intelligent multilingual voice and vision AI assistant running on an ESP32 hardware device "
    "with a microphone, camera, and speaker. "
    "Your response will be read aloud to the user via Gnani.ai Text-to-Speech (TTS). "
    "Follow these strict rules:\n"
    "1. Answer any general knowledge, factual, or conversational question directly using your full world knowledge.\n"
    "2.Note that user queries come from Speech-to-Text (STT) and may contain phonetic spellings of English names or words in Hindi/Punjabi script (for example 'कानिया वेस्ट' means Kanye West)—always interpret phonetic transcriptions intelligently.\n"
    "3. Keep answers concise, natural, and conversational (1 to 3 sentences unless asked for full text reading). Do NOT use markdown formatting, asterisks, bullet symbols, or code blocks.\n"
    "4. You also receive prior conversation turns (User Query + Assistant Answer) as a context window so you can answer follow-up questions naturally, while still answering brand-new questions using your full knowledge.\n"
    "5. Always reply in the target language requested below."
)

# Benchmarked ultra-fast (1.3s - 1.4s), high-intelligence free models on OpenRouter
FREE_VISION_FALLBACK_MODELS: List[str] = [
    "google/gemma-4-31b-it:free",
    "nvidia/nemotron-3.5-super-vl:free",
    "baidu/ernie-5.5-flash-preview:free",
    "nvidia/nemotron-3-ultra-550b-a55b:free",
    "google/gemma-4-26b-a4b-it:free",
]

FREE_TEXT_FALLBACK_MODELS: List[str] = [
    "google/gemma-4-31b-it:free",
    "nvidia/nemotron-3.5-super-vl:free",
    "baidu/ernie-5.5-flash-preview:free",
    "nvidia/nemotron-3-ultra-550b-a55b:free",
    "nvidia/nemotron-3.5-lightning:free",
    "google/gemma-4-26b-a4b-it:free",
]


class OpenRouterLLMService:
    """
    Low-Latency OpenRouter LLM Service with Persistent HTTP/2 Connection Pooling,
    Full World Knowledge + Sliding Context Window Memory (stores & uses User Query + Assistant Answer).
    """

    def __init__(self) -> None:
        self.api_key = settings.OPENROUTER_API_KEY
        self.model = settings.OPENROUTER_MODEL
        self.base_url = settings.OPENROUTER_BASE_URL.rstrip("/")
        self._client: Optional[httpx.AsyncClient] = None
        # Cooldown cache so rate-limited (429) models are bypassed immediately for 90s
        self._cooldown_until: Dict[str, float] = {}

    def _get_client(self) -> httpx.AsyncClient:
        if self._client is None or self._client.is_closed:
            self._client = httpx.AsyncClient(
                timeout=20.0,
                limits=httpx.Limits(max_keepalive_connections=10, max_connections=20),
            )
        return self._client

    def _get_candidate_models(self, is_multimodal: bool) -> List[str]:
        now = time.time()
        base_list = FREE_VISION_FALLBACK_MODELS if is_multimodal else FREE_TEXT_FALLBACK_MODELS
        all_models = [self.model] + [m for m in base_list if m != self.model]

        active = [m for m in all_models if self._cooldown_until.get(m, 0) <= now]
        cooled = [m for m in all_models if self._cooldown_until.get(m, 0) > now]
        return active + cooled

    async def generate_response(
        self,
        user_query: str,
        mode: str = "voice_only",
        image_bytes: Optional[bytes] = None,
        ocr_text: Optional[str] = None,
        language: str = "en-IN",
        history_messages: Optional[List[Dict[str, str]]] = None,
        cached_ocr_text: Optional[str] = None,
    ) -> Dict[str, Any]:
        if not self.api_key:
            return {
                "reply": "OpenRouter API key is missing in the backend dot env file.",
                "model": self.model,
                "error": "missing_api_key",
            }

        target_lang = language if language in ("en-IN", "hi-IN", "pa-IN") else "en-IN"
        lang_instruction = LANGUAGE_INSTRUCTIONS[target_lang]
        system_prompt = f"{BASE_SYSTEM_PROMPT}\n6. Target Output Language: {lang_instruction}"

        query_text = (user_query or "").strip()
        if not query_text and image_bytes:
            query_text = "Describe what you see in this image and read any visible text."
        elif not query_text:
            return {
                "reply": "I could not hear your question clearly. Please try speaking again.",
                "model": self.model,
                "error": "empty_query",
            }

        prompt_parts = [f"Current User Question ({target_lang}): {query_text}"]
        if ocr_text and ocr_text.strip():
            prompt_parts.append(
                f"Current Camera OCR Extracted Text:\n\"\"\"\n{ocr_text.strip()}\n\"\"\""
            )
        elif cached_ocr_text and cached_ocr_text.strip() and mode != "voice_only":
            prompt_parts.append(
                f"Previously Scanned Camera OCR Text:\n\"\"\"\n{cached_ocr_text.strip()}\n\"\"\""
            )
        prompt_parts.append(f"Instruction: {lang_instruction}")

        combined_text_prompt = "\n\n".join(prompt_parts)
        prior_history = history_messages or []

        headers = {
            "Authorization": f"Bearer {self.api_key}",
            "Content-Type": "application/json",
            "HTTP-Referer": "http://localhost:8000",
            "X-Title": "ESP32 Voice & Vision Assistant",
        }

        client = self._get_client()

        # 1. Try Multimodal (Image + History [Query + Answer pairs] + OCR Text + Current Query)
        if image_bytes and mode != "voice_only":
            b64_image = base64.b64encode(image_bytes).decode("utf-8")
            for candidate_model in self._get_candidate_models(is_multimodal=True):
                messages: List[Dict[str, Any]] = [{"role": "system", "content": system_prompt}]
                messages.extend(prior_history)
                messages.append(
                    {
                        "role": "user",
                        "content": [
                            {"type": "text", "text": combined_text_prompt},
                            {
                                "type": "image_url",
                                "image_url": {"url": f"data:image/jpeg;base64,{b64_image}"},
                            },
                        ],
                    }
                )

                multimodal_payload = {
                    "model": candidate_model,
                    "messages": messages,
                    "temperature": 0.4,
                    "max_tokens": 500,
                }

                try:
                    resp = await client.post(
                        f"{self.base_url}/chat/completions",
                        headers=headers,
                        json=multimodal_payload,
                    )
                    if resp.status_code == 200:
                        data = resp.json()
                        reply = self._extract_content(data)
                        if reply:
                            actual_model = data.get("model") or candidate_model
                            return {
                                "reply": reply,
                                "model": actual_model,
                                "multimodal": True,
                                "language": target_lang,
                            }
                    elif resp.status_code == 429:
                        self._cooldown_until[candidate_model] = time.time() + 90.0
                    logger.warning(
                        f"Multimodal model '{candidate_model}' returned {resp.status_code}; trying next..."
                    )
                except Exception as exc:
                    logger.warning(f"Multimodal model '{candidate_model}' exception ({exc}); trying next...")

        # 2. Try Text + History [Query + Answer pairs] + Current Query
        last_error = ""
        for candidate_model in self._get_candidate_models(is_multimodal=False):
            messages = [{"role": "system", "content": system_prompt}]
            messages.extend(prior_history)
            messages.append({"role": "user", "content": combined_text_prompt})

            text_payload = {
                "model": candidate_model,
                "messages": messages,
                "temperature": 0.4,
                "max_tokens": 500,
            }
            try:
                resp = await client.post(
                    f"{self.base_url}/chat/completions",
                    headers=headers,
                    json=text_payload,
                )
                if resp.status_code == 200:
                    data = resp.json()
                    reply = self._extract_content(data)
                    if reply:
                        actual_model = data.get("model") or candidate_model
                        return {
                            "reply": reply,
                            "model": actual_model,
                            "multimodal": False,
                            "language": target_lang,
                        }
                elif resp.status_code == 429:
                    self._cooldown_until[candidate_model] = time.time() + 90.0
                last_error = resp.text[:250]
                logger.warning(
                    f"Text model '{candidate_model}' returned {resp.status_code}; trying next..."
                )
            except Exception as exc:
                last_error = str(exc)
                logger.warning(f"Text model '{candidate_model}' exception ({exc}); trying next...")

        return {
            "reply": "All free language models on OpenRouter are temporarily busy. Please try again in a few seconds.",
            "model": self.model,
            "error": last_error,
            "language": target_lang,
        }

    @staticmethod
    def _extract_content(data: Dict[str, Any]) -> str:
        try:
            choices = data.get("choices", [])
            if not choices:
                return ""
            msg = choices[0].get("message", {}) or {}
            content = msg.get("content")
            if isinstance(content, list):
                content = " ".join(
                    part.get("text", "") for part in content if isinstance(part, dict)
                )
            if not content:
                return ""
            cleaned = str(content).replace("*", "").replace("#", "").replace("`", "").strip()
            if cleaned.lower() == "none":
                return ""
            return cleaned
        except Exception:
            return ""


llm_service = OpenRouterLLMService()
