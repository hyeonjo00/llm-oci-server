"use client";

import { FormEvent } from "react";

type InputProps = {
  value: string;
  maxTokens: number;
  disabled: boolean;
  onChange: (value: string) => void;
  onMaxTokensChange: (value: number) => void;
  onSubmit: () => void;
  onStop: () => void;
};

export function Input({
  value,
  maxTokens,
  disabled,
  onChange,
  onMaxTokensChange,
  onSubmit,
  onStop,
}: InputProps) {
  function handleSubmit(event: FormEvent<HTMLFormElement>) {
    event.preventDefault();
    onSubmit();
  }

  return (
    <form
      onSubmit={handleSubmit}
      className="border-t border-white/10 bg-slate-950/90 px-3 py-3 backdrop-blur-xl sm:px-4 sm:py-4"
    >
      <div className="mx-auto flex w-full max-w-5xl flex-col gap-3 rounded-2xl border border-white/10 bg-white/[0.035] p-3 shadow-2xl shadow-black/20 sm:p-4">
        <label className="flex flex-col gap-2 text-sm text-slate-300">
          <span className="sr-only">Prompt</span>
          <textarea
            value={value}
            onChange={(event) => onChange(event.target.value)}
            disabled={disabled}
            rows={4}
            placeholder="Send a prompt to the local LLM..."
            className="max-h-48 min-h-24 resize-y rounded-xl border border-white/10 bg-slate-950/80 px-4 py-3 text-base leading-6 text-slate-100 outline-none transition placeholder:text-slate-500 focus:border-cyan-300 focus:ring-2 focus:ring-cyan-300/20 disabled:cursor-not-allowed disabled:opacity-70"
          />
        </label>

        <div className="flex flex-col gap-3 md:flex-row md:items-center md:justify-between">
          <label className="grid gap-2 text-sm text-slate-300 sm:grid-cols-[auto_1fr_auto] sm:items-center sm:gap-3">
            <span className="shrink-0 font-medium">Max tokens</span>
            <input
              type="range"
              min={16}
              max={2048}
              step={16}
              value={maxTokens}
              disabled={disabled}
              onChange={(event) => onMaxTokensChange(Number(event.target.value))}
              className="w-full min-w-0 accent-cyan-300 disabled:cursor-not-allowed disabled:opacity-70 sm:w-56"
            />
            <input
              type="number"
              min={1}
              max={8192}
              value={maxTokens}
              disabled={disabled}
              onChange={(event) => onMaxTokensChange(Number(event.target.value))}
              className="h-9 w-28 rounded-lg border border-white/10 bg-slate-950/80 px-2 font-mono text-slate-100 outline-none focus:border-cyan-300 focus:ring-2 focus:ring-cyan-300/20 disabled:cursor-not-allowed disabled:opacity-70"
            />
          </label>

          <div className="grid grid-cols-2 gap-2 sm:flex sm:justify-end">
            {disabled ? (
              <button
                type="button"
                onClick={onStop}
                className="h-10 rounded-lg border border-red-400/40 px-5 text-sm font-medium text-red-100 transition hover:bg-red-400/10 focus:outline-none focus:ring-2 focus:ring-red-300/30"
              >
                Stop
              </button>
            ) : null}
            <button
              type="submit"
              disabled={disabled || value.trim().length === 0}
              className="h-10 rounded-lg bg-cyan-300 px-5 text-sm font-semibold text-slate-950 transition hover:bg-cyan-200 focus:outline-none focus:ring-2 focus:ring-cyan-200/40 disabled:cursor-not-allowed disabled:bg-slate-700 disabled:text-slate-400"
            >
              Send
            </button>
          </div>
        </div>
      </div>
    </form>
  );
}
