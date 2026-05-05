export type ChatMessage = {
  role: "user" | "assistant";
  content: string;
};

type MessageProps = {
  message: ChatMessage;
  isStreaming?: boolean;
};

export function Message({ message, isStreaming = false }: MessageProps) {
  const isUser = message.role === "user";

  return (
    <article
      className={`flex w-full gap-3 ${isUser ? "justify-end" : "justify-start"}`}
    >
      {!isUser ? (
        <div className="mt-1 hidden h-8 w-8 shrink-0 items-center justify-center rounded-xl border border-white/10 bg-cyan-400 text-xs font-bold text-slate-950 shadow-lg shadow-cyan-950/30 sm:flex">
          AI
        </div>
      ) : null}
      <div
        className={`max-w-[min(88%,52rem)] whitespace-pre-wrap rounded-2xl px-4 py-3 text-sm leading-6 shadow-lg sm:px-5 sm:py-4 sm:text-base ${
          isUser
            ? "rounded-br-md bg-cyan-400 text-slate-950 shadow-cyan-950/30"
            : "rounded-bl-md border border-white/10 bg-slate-900/95 text-slate-100 shadow-black/20"
        }`}
      >
        {message.content || renderEmptyAssistant(isStreaming)}
      </div>
    </article>
  );
}

function renderEmptyAssistant(isStreaming: boolean) {
  return (
    <span className="inline-flex items-center gap-2 text-slate-400">
      <span>{isStreaming ? "Generating" : "No response received"}</span>
      {isStreaming ? (
        <span className="inline-flex gap-1" aria-hidden="true">
          <span className="h-1.5 w-1.5 animate-pulse rounded-full bg-cyan-300" />
          <span className="h-1.5 w-1.5 animate-pulse rounded-full bg-cyan-300 [animation-delay:120ms]" />
          <span className="h-1.5 w-1.5 animate-pulse rounded-full bg-cyan-300 [animation-delay:240ms]" />
        </span>
      ) : null}
    </span>
  );
}
