"use client";

import { useEffect, useRef, useState } from "react";
import { Input } from "@/components/Input";
import { ChatMessage, Message } from "@/components/Message";
import { SseStreamError, streamSse } from "@/lib/sse";

type ConnectionState = "idle" | "streaming" | "error";

export function Chat() {
  const [messages, setMessages] = useState<ChatMessage[]>([]);
  const [prompt, setPrompt] = useState("");
  const [maxTokens, setMaxTokens] = useState(200);
  const [isGenerating, setIsGenerating] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [warning, setWarning] = useState<string | null>(null);
  const [connectionState, setConnectionState] = useState<ConnectionState>("idle");
  const abortControllerRef = useRef<AbortController | null>(null);
  const bottomRef = useRef<HTMLDivElement>(null);

  useEffect(() => {
    bottomRef.current?.scrollIntoView({ behavior: "smooth", block: "end" });
  }, [messages, isGenerating, error, warning]);

  useEffect(() => {
    return () => {
      abortControllerRef.current?.abort();
    };
  }, []);

  async function handleSubmit() {
    const trimmedPrompt = prompt.trim();

    if (!trimmedPrompt || isGenerating) {
      return;
    }

    const controller = new AbortController();
    abortControllerRef.current = controller;
    setPrompt("");
    setError(null);
    setWarning(null);
    setIsGenerating(true);
    setConnectionState("streaming");
    setMessages((current) => [
      ...current,
      { role: "user", content: trimmedPrompt },
      { role: "assistant", content: "" },
    ]);

    try {
      await streamSse({
        prompt: trimmedPrompt,
        maxTokens: clampMaxTokens(maxTokens),
        signal: controller.signal,
        onEvent: (event) => {
          if (event.type === "token") {
            setMessages((current) =>
              appendToLatestAssistantMessage(current, event.text),
            );
            return;
          }

          setError(event.message);
        },
        onMalformedEvent: (message) => {
          setWarning(message);
        },
      });
    } catch (streamError) {
      if (streamError instanceof DOMException && streamError.name === "AbortError") {
        setError("Generation stopped.");
      } else if (streamError instanceof SseStreamError) {
        setError(streamError.message);
      } else if (streamError instanceof Error) {
        setError(streamError.message);
      } else {
        setError("Generation failed.");
      }

      setConnectionState("error");
    } finally {
      if (abortControllerRef.current === controller) {
        abortControllerRef.current = null;
      }

      setIsGenerating(false);
      setConnectionState((current) => (current === "streaming" ? "idle" : current));
    }
  }

  function handleStop() {
    abortControllerRef.current?.abort();
  }

  function handleMaxTokensChange(value: number) {
    setMaxTokens(clampMaxTokens(value));
  }

  return (
    <main className="flex min-h-screen bg-[radial-gradient(circle_at_top_left,#123047_0,#07111f_32%,#030712_72%)] text-slate-100">
      <section className="flex min-h-screen w-full flex-col">
        <header className="sticky top-0 z-10 border-b border-white/10 bg-slate-950/80 px-4 py-3 backdrop-blur-xl">
          <div className="mx-auto flex w-full max-w-5xl flex-col gap-3 sm:flex-row sm:items-center sm:justify-between">
            <div className="min-w-0">
              <h1 className="text-lg font-semibold tracking-normal text-white sm:text-xl">
                Local LLM Chat
              </h1>
              <p className="truncate font-mono text-xs text-slate-400 sm:text-sm">
                POST http://localhost:8080/generate
              </p>
            </div>

            <div className="flex items-center gap-3 rounded-full border border-white/10 bg-white/[0.03] px-3 py-2 text-xs text-slate-300">
              <span
                className={`h-2.5 w-2.5 rounded-full ${connectionIndicatorClass(
                  connectionState,
                )}`}
                aria-hidden="true"
              />
              <span>{connectionLabel(connectionState)}</span>
            </div>
          </div>
        </header>

        <div className="flex-1 overflow-y-auto px-3 py-5 sm:px-4 sm:py-8">
          <div className="mx-auto flex w-full max-w-5xl flex-col gap-4">
            {messages.length === 0 ? (
              <div className="mx-auto mt-10 w-full max-w-2xl rounded-2xl border border-white/10 bg-white/[0.04] p-6 text-center shadow-2xl shadow-black/20 sm:mt-20 sm:p-8">
                <div className="mx-auto mb-4 flex h-11 w-11 items-center justify-center rounded-2xl bg-cyan-400 text-lg font-bold text-slate-950">
                  AI
                </div>
                <h2 className="text-xl font-semibold text-white">
                  Ask the local model
                </h2>
                <p className="mt-2 text-sm leading-6 text-slate-400">
                  Prompts stream from the C++ backend as SSE token events.
                </p>
              </div>
            ) : (
              messages.map((message, index) => (
                <Message
                  key={`${message.role}-${index}`}
                  message={message}
                  isStreaming={
                    isGenerating &&
                    index === messages.length - 1 &&
                    message.role === "assistant"
                  }
                />
              ))
            )}

            {isGenerating ? (
              <div className="px-1 text-sm text-cyan-200">Generating...</div>
            ) : null}

            {error ? (
              <div className="rounded-xl border border-red-400/30 bg-red-950/50 px-4 py-3 text-sm leading-6 text-red-100 shadow-lg shadow-red-950/20">
                {error}
              </div>
            ) : null}

            {warning ? (
              <div className="rounded-xl border border-amber-300/25 bg-amber-950/30 px-4 py-3 text-sm leading-6 text-amber-100">
                {warning}
              </div>
            ) : null}

            <div ref={bottomRef} />
          </div>
        </div>

        <Input
          value={prompt}
          maxTokens={maxTokens}
          disabled={isGenerating}
          onChange={setPrompt}
          onMaxTokensChange={handleMaxTokensChange}
          onSubmit={handleSubmit}
          onStop={handleStop}
        />
      </section>
    </main>
  );
}

function clampMaxTokens(value: number) {
  if (!Number.isFinite(value)) {
    return 200;
  }

  return Math.min(8192, Math.max(1, Math.round(value)));
}

function appendToLatestAssistantMessage(messages: ChatMessage[], text: string) {
  const next = [...messages];

  for (let index = next.length - 1; index >= 0; index -= 1) {
    if (next[index].role === "assistant") {
      next[index] = {
        ...next[index],
        content: next[index].content + text,
      };
      break;
    }
  }

  return next;
}

function connectionIndicatorClass(state: ConnectionState) {
  if (state === "streaming") {
    return "bg-cyan-300 shadow-[0_0_18px_rgba(103,232,249,0.85)]";
  }

  if (state === "error") {
    return "bg-red-400 shadow-[0_0_18px_rgba(248,113,113,0.75)]";
  }

  return "bg-emerald-400 shadow-[0_0_18px_rgba(52,211,153,0.55)]";
}

function connectionLabel(state: ConnectionState) {
  if (state === "streaming") {
    return "Streaming";
  }

  if (state === "error") {
    return "Needs attention";
  }

  return "Ready";
}
