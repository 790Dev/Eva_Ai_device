#include "net_client.h"
#include "audio_hal.h"
#include "config.h"
#include "display_hal.h"
#include <WiFi.h>

// Helper to URL-decode %XX headers sent by FastAPI (e.g. X-STT-Transcript,
// X-LLM-Reply)
static String url_decode(const String &str) {
  String decoded = "";
  char temp[] = "0x00";
  unsigned int len = str.length();
  unsigned int i = 0;
  while (i < len) {
    char c = str.charAt(i);
    if (c == '+') {
      decoded += ' ';
      i++;
    } else if (c == '%' && i + 2 < len) {
      temp[2] = str.charAt(i + 1);
      temp[3] = str.charAt(i + 2);
      decoded += (char)strtol(temp, NULL, 16);
      i += 3;
    } else {
      decoded += c;
      i++;
    }
  }
  return decoded;
}

bool backend_send_query_and_play_response(const uint8_t *wavData, size_t wavLen,
                                          const uint8_t *jpegData,
                                          size_t jpegLen, const char *mode) {
  WiFiClient client;
  client.setTimeout(45);

  display_show_status("Uploading to AI...", BACKEND_HOST);
  Serial.printf("[Net] Connecting to %s:%d...\n", BACKEND_HOST, BACKEND_PORT);
  if (!client.connect(BACKEND_HOST, BACKEND_PORT)) {
    Serial.println("[Net] Connection to backend server failed!");
    display_show_status("Server Offline!", "Check Laptop IP");
    return false;
  }

  const String boundary = "----ESP32MultimodalBoundary7MA4YWxkTrZu0gW";

  String partMode = "--" + boundary +
                    "\r\n"
                    "Content-Disposition: form-data; name=\"mode\"\r\n\r\n" +
                    String(mode) + "\r\n";

  String partFmt =
      "--" + boundary +
      "\r\n"
      "Content-Disposition: form-data; name=\"response_format\"\r\n\r\n"
      "pcm\r\n";

  String partAudioHdr = "--" + boundary +
                        "\r\n"
                        "Content-Disposition: form-data; name=\"audio\"; "
                        "filename=\"query.wav\"\r\n"
                        "Content-Type: audio/wav\r\n\r\n";

  String partImageHdr = "";
  if (jpegData != nullptr && jpegLen > 0) {
    partImageHdr = "\r\n--" + boundary +
                   "\r\n"
                   "Content-Disposition: form-data; name=\"image\"; "
                   "filename=\"frame.jpg\"\r\n"
                   "Content-Type: image/jpeg\r\n\r\n";
  }

  String closingBoundary = "\r\n--" + boundary + "--\r\n";

  size_t contentLength = partMode.length() + partFmt.length() +
                         partAudioHdr.length() + wavLen +
                         closingBoundary.length();

  if (jpegData != nullptr && jpegLen > 0) {
    contentLength += partImageHdr.length() + jpegLen;
  }

  // Send HTTP Request Headers
  client.printf("POST %s HTTP/1.1\r\n", BACKEND_PATH);
  client.printf("Host: %s:%d\r\n", BACKEND_HOST, BACKEND_PORT);
  client.printf("Content-Type: multipart/form-data; boundary=%s\r\n",
                boundary.c_str());
  client.printf("Content-Length: %u\r\n", (unsigned)contentLength);
  client.print("Connection: close\r\n\r\n");

  // Send form fields + binary audio + optional binary image in chunks
  client.print(partMode);
  client.print(partFmt);
  client.print(partAudioHdr);

  const size_t txChunk = 4096;
  for (size_t offset = 0; offset < wavLen; offset += txChunk) {
    size_t n = (offset + txChunk <= wavLen) ? txChunk : (wavLen - offset);
    client.write(wavData + offset, n);
  }

  if (jpegData != nullptr && jpegLen > 0) {
    client.print(partImageHdr);
    for (size_t offset = 0; offset < jpegLen; offset += txChunk) {
      size_t n = (offset + txChunk <= jpegLen) ? txChunk : (jpegLen - offset);
      client.write(jpegData + offset, n);
    }
  }

  client.print(closingBoundary);
  display_show_status("AI Thinking...", "STT + OCR + LLM");
  Serial.println(
      "[Net] Upload complete. Waiting for STT + OCR + Gemma-4 + TTS stream...");

  bool isChunked = false;
  uint32_t waitStart = millis();
  while (client.connected() && !client.available()) {
    if (millis() - waitStart > 45000) {
      Serial.println("[Net] Timeout waiting for backend response!");
      display_show_status("AI Timeout!", "Try again");
      client.stop();
      return false;
    }
    delay(5);
  }

  String sttText = "";
  String llmReply = "";

  // Parse HTTP headers
  while (client.connected()) {
    String line = client.readStringUntil('\n');
    line.trim();
    if (line.length() == 0) {
      break; // End of HTTP headers
    }
    if (line.startsWith("X-STT-Transcript:")) {
      sttText = url_decode(line.substring(17));
      sttText.trim();
      Serial.printf("[Backend STT] %s\n", sttText.c_str());
    } else if (line.startsWith("X-OCR-Text:")) {
      Serial.printf("[Backend OCR] %s\n", line.c_str());
    } else if (line.startsWith("X-LLM-Reply:")) {
      llmReply = url_decode(line.substring(12));
      llmReply.trim();
      Serial.printf("[Backend LLM] %s\n", llmReply.c_str());
    } else if (line.equalsIgnoreCase("Transfer-Encoding: chunked")) {
      isChunked = true;
    }
  }

  // Show the transcribed question & AI answer on the OLED Screen while
  // speaking!
  display_show_conversation(sttText, llmReply);

  // Stream raw 16kHz 16-bit Mono PCM payload directly to MAX98357A I2S speaker
  Serial.println("[Audio] Streaming spoken answer to speaker...");
  uint8_t rxBuf[2048];
  size_t totalPcmPlayed = 0;

  if (isChunked) {
    while (client.connected() || client.available()) {
      String hexLine = client.readStringUntil('\n');
      hexLine.trim();
      if (hexLine.length() == 0)
        continue;
      long chunkSize = strtol(hexLine.c_str(), NULL, 16);
      if (chunkSize <= 0)
        break;

      long remaining = chunkSize;
      while (remaining > 0 && (client.connected() || client.available())) {
        size_t toRead = (remaining > (long)sizeof(rxBuf)) ? sizeof(rxBuf)
                                                          : (size_t)remaining;
        int bytesRead = client.readBytes(rxBuf, toRead);
        if (bytesRead <= 0)
          break;
        audio_play_pcm_chunk(rxBuf, (size_t)bytesRead);
        remaining -= bytesRead;
        totalPcmPlayed += bytesRead;
      }
      client.readStringUntil('\n');
    }
  } else {
    while (client.connected() || client.available()) {
      int avail = client.available();
      if (avail > 0) {
        size_t toRead =
            ((size_t)avail > sizeof(rxBuf)) ? sizeof(rxBuf) : (size_t)avail;
        int bytesRead = client.read(rxBuf, toRead);
        if (bytesRead > 0) {
          audio_play_pcm_chunk(rxBuf, (size_t)bytesRead);
          totalPcmPlayed += bytesRead;
        }
      } else {
        delay(2);
      }
    }
  }

  audio_speaker_silence();
  client.stop();
  Serial.printf("[Audio] Playback finished (%u PCM bytes played).\n",
                (unsigned)totalPcmPlayed);
  return totalPcmPlayed > 0;
}
