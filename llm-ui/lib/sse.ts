export type SseEvent =
  | { type: "token"; text: string }
  | { type: "error"; message: string };

export class SseStreamError extends Error {
  constructor(message: string) {
    super(message);
    this.name = "SseStreamError";
  }
}

type StreamSseOptions = {
  prompt: string;
  maxTokens: number;
  signal: AbortSignal;
  onEvent: (event: SseEvent) => void;
  onMalformedEvent?: (message: string) => void;
};

const ENDPOINT = "http://localhost:8080/generate";

export async function streamSse({
  prompt,
  maxTokens,
  signal,
  onEvent,
  onMalformedEvent,
}: StreamSseOptions) {
  const response = await fetch(ENDPOINT, {
    method: "POST",
    headers: {
      "Content-Type": "application/json",
      Accept: "text/event-stream",
    },
    body: JSON.stringify({ prompt, max_tokens: maxTokens }),
    signal,
  });

  if (!response.ok) {
    throw new Error(await formatHttpError(response));
  }

  if (!response.body) {
    throw new Error("Response body is not readable");
  }

  const reader = response.body.getReader();
  const decoder = new TextDecoder();
  let buffer = "";
  let cancelReader = false;

  try {
    while (true) {
      if (signal.aborted) {
        throw abortError();
      }

      const { done, value } = await reader.read();

      if (done) {
        break;
      }

      buffer += decoder.decode(value, { stream: true });
      const normalized = normalizeLineEndings(buffer);
      const messages = normalized.split("\n\n");
      buffer = messages.pop() ?? "";

      for (const rawMessage of messages) {
        const parsed = parseSseMessage(rawMessage);

        if (!parsed.ok) {
          onMalformedEvent?.(parsed.reason);
          continue;
        }

        onEvent(parsed.event);

        if (parsed.event.type === "error") {
          cancelReader = true;
          throw new SseStreamError(parsed.event.message);
        }
      }
    }

    buffer += decoder.decode();

    if (buffer.trim().length > 0) {
      const parsed = parseSseMessage(normalizeLineEndings(buffer));

      if (!parsed.ok) {
        onMalformedEvent?.(parsed.reason);
      } else {
        onEvent(parsed.event);

        if (parsed.event.type === "error") {
          cancelReader = true;
          throw new SseStreamError(parsed.event.message);
        }
      }
    }
  } finally {
    if (cancelReader || signal.aborted) {
      try {
        await reader.cancel();
      } catch {
        // The stream may already be closed by fetch abort or the server.
      }
    }

    reader.releaseLock();
  }
}

type ParseResult =
  | { ok: true; event: SseEvent }
  | { ok: false; reason: string };

function parseSseMessage(rawMessage: string): ParseResult {
  const lines = rawMessage.split("\n");
  let eventType = "";
  const dataLines: string[] = [];

  for (const line of lines) {
    if (line.startsWith("event:")) {
      eventType = line.slice(6).trim();
      continue;
    }

    if (line.startsWith("data:")) {
      dataLines.push(line.slice(5).trimStart());
    }
  }

  if (!eventType || dataLines.length === 0) {
    return { ok: false, reason: "Ignored malformed SSE event." };
  }

  try {
    const payload: unknown = JSON.parse(dataLines.join("\n"));

    if (eventType === "token" && isRecord(payload)) {
      const text = payload.text;
      return typeof text === "string"
        ? { ok: true, event: { type: "token", text } }
        : { ok: false, reason: "Token event did not include text." };
    }

    if (eventType === "error" && isRecord(payload)) {
      const message = payload.message;
      return typeof message === "string"
        ? { ok: true, event: { type: "error", message } }
        : { ok: false, reason: "Error event did not include message." };
    }
  } catch {
    return { ok: false, reason: "Received malformed SSE JSON." };
  }

  return { ok: false, reason: `Ignored unsupported SSE event: ${eventType}.` };
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === "object" && value !== null;
}

function normalizeLineEndings(value: string) {
  return value.replace(/\r\n/g, "\n").replace(/\r/g, "\n");
}

async function formatHttpError(response: Response) {
  const body = await readShortBody(response);
  const status = `Backend request failed (${response.status} ${response.statusText || "HTTP error"})`;
  return body ? `${status}: ${body}` : status;
}

async function readShortBody(response: Response) {
  try {
    const text = await response.text();
    return text.trim().slice(0, 240);
  } catch {
    return "";
  }
}

function abortError() {
  return new DOMException("The streaming request was aborted.", "AbortError");
}
