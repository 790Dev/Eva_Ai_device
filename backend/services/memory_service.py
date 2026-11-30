import time
from collections import deque
from typing import Dict, List, Optional, Any


class LowLatencyMemoryService:
    """
    Ultra-Fast In-Memory Sliding Context Window (<0.1ms lookup overhead).
    - Keeps the last `max_turns` (default 5 turns = 10 messages) per session_id in a ring buffer (`deque`).
    - Caches the most recent OCR text & image description so follow-up voice-only questions
      (e.g., "What was the expiry date on that bottle?", "और इसकी खुराक क्या थी?") can answer
      immediately without needing to take a new photo or re-upload large Base64 images.
    - Never re-sends old Base64 images in history messages, keeping LLM prompt tokens tiny and latency minimal.
    """

    def __init__(self, max_turns: int = 5, ttl_seconds: int = 1800) -> None:
        self.max_turns = max_turns
        self.ttl_seconds = ttl_seconds
        self._sessions: Dict[str, Dict[str, Any]] = {}

    def _get_or_create_session(self, session_id: str) -> Dict[str, Any]:
        now = time.time()
        sess = self._sessions.get(session_id)
        if sess is None or (now - sess["updated_at"] > self.ttl_seconds):
            sess = {
                "turns": deque(maxlen=self.max_turns),
                "last_ocr_text": "",
                "updated_at": now,
            }
            self._sessions[session_id] = sess
        return sess

    def get_history_messages(self, session_id: str = "default") -> List[Dict[str, str]]:
        """
        Return lightweight OpenAI-compatible [{"role": "user", ...}, {"role": "assistant", ...}]
        messages for the sliding window.
        """
        sess = self._get_or_create_session(session_id)
        messages: List[Dict[str, str]] = []
        for turn in sess["turns"]:
            messages.append({"role": "user", "content": turn["user"]})
            messages.append({"role": "assistant", "content": turn["assistant"]})
        return messages

    def get_last_ocr_text(self, session_id: str = "default") -> str:
        sess = self._get_or_create_session(session_id)
        return sess.get("last_ocr_text", "")

    def add_turn(
        self,
        session_id: str,
        user_query: str,
        assistant_reply: str,
        ocr_text: Optional[str] = None,
        language: str = "en-IN",
    ) -> int:
        """
        Record a completed turn in O(1) time.
        If OCR text was extracted in this turn, attach a compact summary to the user turn
        and cache `last_ocr_text` for follow-up questions.
        Returns the current number of stored turns.
        """
        sess = self._get_or_create_session(session_id)
        sess["updated_at"] = time.time()

        clean_ocr = (ocr_text or "").strip()
        if clean_ocr:
            sess["last_ocr_text"] = clean_ocr[:400]
            user_stored = f"{user_query.strip()} [Camera OCR Context: {clean_ocr[:220]}]"
        else:
            user_stored = user_query.strip()

        sess["turns"].append(
            {
                "user": user_stored,
                "assistant": assistant_reply.strip(),
                "language": language,
                "timestamp": round(sess["updated_at"], 1),
            }
        )
        return len(sess["turns"])

    def get_session_info(self, session_id: str = "default") -> Dict[str, Any]:
        sess = self._get_or_create_session(session_id)
        return {
            "session_id": session_id,
            "turn_count": len(sess["turns"]),
            "max_turns": self.max_turns,
            "last_ocr_text": sess["last_ocr_text"],
            "turns": list(sess["turns"]),
        }

    def clear_session(self, session_id: str = "default") -> None:
        if session_id in self._sessions:
            del self._sessions[session_id]


memory_service = LowLatencyMemoryService(max_turns=5)
