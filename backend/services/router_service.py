import re
from typing import Dict, Any

# Keywords indicating the user is asking about an image, object, or scene
VISION_KEYWORDS = {
    "see", "look", "front of me", "what is this", "what's this", "describe",
    "holding", "showing", "camera", "picture", "photo", "image", "color",
    "colour", "where is", "identify", "recognize", "scene", "object", "around me",
}

# Keywords indicating the user specifically wants to read text / OCR
OCR_KEYWORDS = {
    "read", "written", "text", "say", "says", "label", "sign", "book", "page",
    "receipt", "bill", "price", "medicine", "bottle", "expiry", "ingredients",
    "translate", "document", "letter", "screen", "note", "card", "number", "spell",
}


class QueryRouterService:
    """
    Determines whether a user request is:
      1. "voice_only"   -> General spoken query (no image needed)
      2. "vision_ocr"   -> Image + Voice query focusing on reading text (OCR + Vision LLM)
      3. "vision_scene" -> Image + Voice query focusing on objects/surroundings (OCR + Vision LLM)
    """

    def classify(self, transcript: str, has_image: bool, explicit_mode: str = "auto") -> Dict[str, Any]:
        clean = (transcript or "").strip().lower()
        explicit = (explicit_mode or "auto").strip().lower()

        wants_ocr = any(kw in clean for kw in OCR_KEYWORDS)
        wants_vision = wants_ocr or any(kw in clean for kw in VISION_KEYWORDS)

        if explicit == "voice":
            mode = "voice_only"
            use_image = False
            run_ocr = False
        elif explicit in ("vision", "ocr", "image"):
            mode = "vision_ocr" if wants_ocr or explicit == "ocr" else "vision_scene"
            use_image = has_image
            run_ocr = has_image
        else:
            # Auto mode:
            # If an image is attached, we check if the user asked a general non-visual question
            # or a visual/OCR question. By default, if an image was captured by the user pressing
            # the Vision button, we always use the image and run OCR so text in the frame is never missed.
            if not has_image:
                mode = "voice_only"
                use_image = False
                run_ocr = False
            else:
                mode = "vision_ocr" if wants_ocr else "vision_scene"
                use_image = True
                run_ocr = True

        return {
            "mode": mode,
            "use_image": use_image,
            "run_ocr": run_ocr,
            "wants_ocr_keywords": wants_ocr,
            "wants_vision_keywords": wants_vision,
            "camera_missing_warning": (wants_vision and not has_image),
        }


router_service = QueryRouterService()
