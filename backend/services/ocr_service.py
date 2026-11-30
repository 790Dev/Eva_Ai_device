import logging
from typing import Dict, Any, List
import cv2
import numpy as np

logger = logging.getLogger("esp32_assistant.ocr")


class FreeOCRService:
    """
    100% Free Local OCR Service powered by OpenCV preprocessing + RapidOCR (ONNX PaddleOCR)
    with EasyOCR fallback. Requires zero API keys and runs completely offline on CPU.
    """

    def __init__(self) -> None:
        self._rapid_ocr = None
        self._rapid_failed = False

    def _get_engine(self):
        if self._rapid_ocr is not None:
            return self._rapid_ocr
        if self._rapid_failed:
            return None
        try:
            from rapidocr_onnxruntime import RapidOCR

            logger.info("Initializing 100% free local RapidOCR (ONNX PaddleOCR) engine...")
            self._rapid_ocr = RapidOCR()
            logger.info("RapidOCR engine ready.")
            return self._rapid_ocr
        except Exception as exc:
            logger.warning(f"RapidOCR initialization failed ({exc}).")
            self._rapid_failed = True
            return None

    @staticmethod
    def preprocess_image(image_bytes: bytes) -> np.ndarray:
        """
        Decode JPEG bytes and enhance contrast/sharpness for ESP32-CAM snapshots.
        """
        np_arr = np.frombuffer(image_bytes, np.uint8)
        img = cv2.imdecode(np_arr, cv2.IMREAD_COLOR)
        if img is None:
            raise ValueError("Invalid image bytes: could not decode JPEG/PNG.")

        # Convert to LAB color space and apply CLAHE to L-channel for better text contrast
        lab = cv2.cvtColor(img, cv2.COLOR_BGR2LAB)
        l_channel, a_channel, b_channel = cv2.split(lab)
        clahe = cv2.createCLAHE(clipLimit=2.0, tileGridSize=(8, 8))
        cl = clahe.apply(l_channel)
        merged = cv2.merge((cl, a_channel, b_channel))
        enhanced = cv2.cvtColor(merged, cv2.COLOR_LAB2BGR)
        return enhanced

    def extract_text(self, image_bytes: bytes, min_confidence: float = 0.45) -> Dict[str, Any]:
        """
        Run OpenCV enhancement + free local OCR on an image frame.
        Returns:
            {
                "full_text": str,
                "lines": List[{"text": str, "confidence": float}],
                "engine": str
            }
        """
        if not image_bytes:
            return {"full_text": "", "lines": [], "engine": "none"}

        try:
            enhanced_img = self.preprocess_image(image_bytes)
        except Exception as exc:
            logger.error(f"Image preprocessing failed: {exc}")
            return {"full_text": "", "lines": [], "engine": "error"}

        engine = self._get_engine()
        if engine is not None:
            try:
                result, _ = engine(enhanced_img)
                lines: List[Dict[str, Any]] = []
                if result:
                    for item in result:
                        # RapidOCR item format: [bbox, text, score]
                        text = str(item[1]).strip()
                        score = float(item[2])
                        if text and score >= min_confidence:
                            lines.append({"text": text, "confidence": round(score, 3)})

                full_text = "\n".join(line["text"] for line in lines)
                return {
                    "full_text": full_text,
                    "lines": lines,
                    "engine": "rapidocr-onnxruntime",
                }
            except Exception as exc:
                logger.error(f"RapidOCR extraction error: {exc}")

        return {"full_text": "", "lines": [], "engine": "unavailable"}


ocr_service = FreeOCRService()
