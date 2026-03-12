import { useCallback, useEffect, useMemo, useRef, useState } from 'react'
import CodeMirror from '@uiw/react-codemirror'
import type { ReactCodeMirrorRef } from '@uiw/react-codemirror'
import { StreamLanguage } from '@codemirror/language'
import { toggleComment } from '@codemirror/commands'
import { lua } from '@codemirror/legacy-modes/mode/lua'
import { autocompletion } from '@codemirror/autocomplete'
import { EditorView, keymap } from '@codemirror/view'
import { Prec } from '@codemirror/state'
import type { Completion, CompletionContext } from '@codemirror/autocomplete'
import { monokai } from '@uiw/codemirror-theme-monokai'
import { FontAwesomeIcon } from '@fortawesome/react-fontawesome'
import { faRotateRight, faEraser, faXmark, faPlus, faPlay, faChevronRight, faChevronLeft, faChevronDown, faTerminal } from '@fortawesome/free-solid-svg-icons'

import './App.css'

type ConnectionState = 'disconnected' | 'connecting' | 'connected'
type ConsoleLevel = 'stdout' | 'stderr' | 'info' | 'error'

type ConsoleEntry = {
  id: string
  ts: number
  level: ConsoleLevel
  text: string
  type?: 'log' | 'command'
}

type RuntimeCompletionItem = {
  label: string
  kind: string
  detail?: string
  insertText?: string
}

type EditorFile = {
  id: string
  name: string
  code: string
}

const WS_URL = (() => {
  if (typeof window === 'undefined') {
    return 'ws://127.0.0.1:17321'
  }
  const wsProto = window.location.protocol === 'https:' ? 'wss:' : 'ws:'
  return `${wsProto}//${window.location.host}`
})()

const LUA_KEYWORDS = [
  'and', 'break', 'do', 'else', 'elseif', 'end', 'false', 'for', 'function', 'if', 'in', 'local',
  'nil', 'not', 'or', 'repeat', 'return', 'then', 'true', 'until', 'while',
]

const LUA_SNIPPETS: Completion[] = [
  { label: 'function', type: 'keyword', apply: 'function(name)\n  \nend' },
  { label: 'for', type: 'keyword', apply: 'for i = 1, 16 do\n  \nend' },
  { label: 'clock.run', type: 'function', apply: 'clock.run(function()\n  \nend)' },
  { label: 'metro.start', type: 'function', apply: 'metro.start(1, 0.25, 0, 0)' },
  { label: 'o', type: 'variable' },
  { label: 'o.loop.play', type: 'function' },
  { label: 'o.loop.stop', type: 'function' },
]

const CONNECTION_STYLES: Record<ConnectionState, string> = {
  connected: 'bg-mono-green text-mono-bg',
  connecting: 'bg-mono-yellow text-mono-bg',
  disconnected: 'border border-mono-border text-mono-muted',
}

function toCmType(kind: string): Completion['type'] {
  if (kind === 'function') return 'function'
  if (kind === 'keyword') return 'keyword'
  if (kind === 'module') return 'class'
  if (kind === 'snippet') return 'snippet'
  return 'variable'
}

function App() {
  const cmRef = useRef<ReactCodeMirrorRef>(null)
  const wsRef = useRef<WebSocket | null>(null)
  const requestResolvers = useRef(new Map<string, (payload: any) => void>())
  const reconnectTimerRef = useRef<number | null>(null)
  const shouldReconnectRef = useRef(true)
  const fileCounterRef = useRef(2)
  const consoleScrollRef = useRef<HTMLDivElement>(null)

  const [connection, setConnection] = useState<ConnectionState>('disconnected')
  const [consoleOpen, setConsoleOpen] = useState(true)
  const [files, setFiles] = useState<EditorFile[]>([
  {
    id: 'file-1',
    name: 'getting-started.lua',
    code: [
    '-- delete all existing loops',
    'loops = o.list()',
    'for i = 1, #loops do',
    '  o.delete(loops[i])',
    'end',
    '',
    '-- create 4 loops: 1s, 2s, 3s, 4s',
    'created = {}',
    'for seconds = 1, 4 do',
    '  loop_id = o.create({ seconds = seconds })',
    '  o.set(loop_id, {',
    '    pan = 0.0,',
    '    db = 0.0,',
    '    reverb = 0.2,',
    '    keep = 0.0,',
    '  })',
    '  created[#created + 1] = loop_id',
    'end',
    '',
    "print('created loops', table.unpack(created))",
    '',
    "print('lico ready')",
    '',
    '',
    '-- Globals only: selections run as separate chunks, so avoid top-level local.',
    '',
    '-- 1) Create a loop (fixed allocation rules are handled by host/engine).',
    'loop_id = o.create({ seconds = 4.0 })',
    "print('created loop_id', loop_id)",
    '',
    '-- 2) Inspect current loops and the loop snapshot.',
    'loops = o.list()',
    "print('loop count', #loops)",
    'loop_state = o.get(loop_id)',
    "print('loop state', loop_state and loop_state.seconds, loop_state and loop_state.playing)",
    '',
    '-- 3) Update loop target parameters.',
    'o.set(loop_id, {',
    '  seconds = 6.0,',
    '  pan = -0.35,',
    '  pan_slew = 1.0,',
    '  db = -6.0,',
    '  db_slew = 1.0,',
    '  input = 0.8,',
    '  pre = 0.2,',
    '  rec = 1.0,',
    '})',
    '',
    '-- 4) Transport commands.',
    'o.record(loop_id, true)',
    'o.play(loop_id, true)',
    'o.jump(loop_id, 1.0)',
    'o.jumpn(loop_id, 0.5)',
    '',
    '-- 5) Cleanup when needed.',
    '-- o.record(loop_id, false)',
    '-- o.play(loop_id, false)',
    '-- o.delete(loop_id)',
    '',
    '-- Optional globals (bridge-dependent naming):',
    '-- o.set_engine({ input = 0.75, dry = 0.9, wet = 0.2, reverb = 0.15 })',
    '-- engine_state = o.get_engine()',
    '',
    '-- NOTE: when running selected segments, use globals for shared state.',
    '-- Top-level `local` variables are chunk-scoped and will not persist across runs.',
    '',
    '-- core module: util',
    "print('util.clamp(12, 0, 5) =>', util.clamp(12, 0, 5))",
    "print('util.linlin(0, 10, 0, 1, 5) =>', util.linlin(0, 10, 0, 1, 5))",
    '',
    '-- core module: musicutil / MusicUtil',
    "print('A4 freq =>', musicutil.note_num_to_freq(69))",
    "print('freq 440 -> midi =>', MusicUtil.freq_to_note_num(440))",
    '',
    '-- core module: sequins / S',
    "seq = S{ 'kick', 'snare', 'hat' }",
    "print('sequins step 1 =>', seq())",
    "print('sequins step 2 =>', seq())",
    "print('sequins step 3 =>', seq())",
    '',
    '-- core module: lattice / Lattice',
    'lat = Lattice:new{ auto = true, ppqn = 24 }',
    'sp = lat:new_sprocket({',
    '  division = 1/4,',
    '  action = function(t)',
    "    print('lattice tick transport', t)",
    '  end',
    '})',
    'lat:start()',
    '',
    '-- clock example 1: store clock id and cancel it later (isms style)',
    'clock.internal.set_tempo(120)',
    'beat_count = 0',
    'beat_clock_id = nil',
    'beat_clock_id = clock.run(function()',
    '  while true do',
    '    clock.sync(1)',
    '    beat_count = beat_count + 1',
    "    print('beat @120bpm', beat_count, clock.get_beats())",
    '    if beat_count >= 8 then',
    "      print('canceling beat clock', beat_clock_id)",
    '      clock.cancel(beat_clock_id)',
    '      break',
    '    end',
    '  end',
    'end)',
    "print('started beat clock id', beat_clock_id)",
    '',
    '-- clock example 2: print every half beat',
    'half_id = nil',
    'half_count = 0',
    'half_id = clock.run(function()',
    '  while true do',
    '    clock.sync(0.5)',
    '    half_count = half_count + 1',
    "    print('half-beat', clock.get_beats())",
    '    if half_count >= 6 then',
    "      print('canceling half-beat clock', half_id)",
    '      clock.cancel(half_id)',
    '      break',
    '    end',
    '  end',
    'end)',
    "print('started half-beat clock id', half_id)",
    '',
    '-- metro example',
    'metro.event.tick = function(i, stage)',
    "  print('metro', i, stage)",
    'end',
    'metro.start(1, 0.25, 4, 0)',
  ].join('\n'),
  }])
  const [activeFileId, setActiveFileId] = useState<string>('file-1')
  const [consoleEntries, setConsoleEntries] = useState<ConsoleEntry[]>([])
  const [expandedCommandIds, setExpandedCommandIds] = useState<Set<string>>(new Set())

  const activeFile = useMemo(() => {
    return files.find((file) => file.id === activeFileId) ?? files[0]
  }, [activeFileId, files])

  const appendConsole = useCallback((entry: Omit<ConsoleEntry, 'id'>) => {
    const id = `console_${entry.ts}_${Math.random().toString(36).slice(2, 8)}`
    setConsoleEntries((prev) => [...prev, { ...entry, id }])
    requestAnimationFrame(() => {
      const el = consoleScrollRef.current
      if (el) el.scrollTop = el.scrollHeight
    })
  }, [])

  const appendCommandConsole = useCallback((text: string) => {
    appendConsole({
      ts: Date.now(),
      level: 'info',
      type: 'command',
      text,
    })
  }, [appendConsole])

  const nextRequestId = useCallback(() => `req_${Date.now()}_${Math.random().toString(36).slice(2, 8)}`, [])

  const sendCommand = useCallback((payload: Record<string, unknown>) => {
    const ws = wsRef.current
    if (!ws || ws.readyState !== WebSocket.OPEN) {
      appendConsole({ ts: Date.now(), level: 'error', text: 'runtime is disconnected' })
      return false
    }
    ws.send(JSON.stringify(payload))
    return true
  }, [appendConsole])

  const requestCompletion = useCallback(
    (doc: string, line: number, column: number): Promise<RuntimeCompletionItem[]> => {
      return new Promise((resolve) => {
        const requestId = nextRequestId()
        requestResolvers.current.set(requestId, (payload: any) => {
          resolve(Array.isArray(payload.items) ? payload.items : [])
        })
        const ok = sendCommand({
          type: 'completion_request',
          requestId,
          code: doc,
          cursor: { line, column },
          maxItems: 64,
        })
        if (!ok) {
          requestResolvers.current.delete(requestId)
          resolve([])
        }
      })
    },
    [nextRequestId, sendCommand],
  )

  const connect = useCallback(() => {
    if (!shouldReconnectRef.current) {
      return
    }
    setConnection('connecting')
    const ws = new WebSocket(WS_URL)
    wsRef.current = ws

    ws.onopen = () => {
      if (ws !== wsRef.current) {
        ws.close()
        return
      }
      setConnection('connected')
      sendCommand({ type: 'hello', clientName: 'oooo-web', protocolVersion: '1' })
    }

    ws.onmessage = (event) => {
      try {
        const msg = JSON.parse(event.data)
        const type = msg.type
        if (type === 'console') {
          appendConsole({ ts: msg.ts ?? Date.now(), level: msg.stream ?? 'info', text: msg.text ?? '' })
          return
        }
        if (type === 'error') {
          appendConsole({ ts: Date.now(), level: 'error', text: msg.message ?? 'unknown runtime error' })
          if (msg.requestId && requestResolvers.current.has(msg.requestId)) {
            requestResolvers.current.get(msg.requestId)?.({ items: [] })
            requestResolvers.current.delete(msg.requestId)
          }
          return
        }
        if (type === 'completion_response' && msg.requestId) {
          const fn = requestResolvers.current.get(msg.requestId)
          if (fn) {
            fn(msg)
            requestResolvers.current.delete(msg.requestId)
          }
          return
        }
      } catch {
        appendConsole({ ts: Date.now(), level: 'error', text: 'failed to parse runtime response' })
      }
    }

    ws.onclose = () => {
      if (!shouldReconnectRef.current) {
        return
      }
      if (ws !== wsRef.current) {
        return
      }
      setConnection('disconnected')
      reconnectTimerRef.current = window.setTimeout(() => {
        connect()
      }, 1200)
    }

    ws.onerror = () => {
      setConnection('disconnected')
    }
  }, [appendConsole, sendCommand])

  useEffect(() => {
    shouldReconnectRef.current = true
    connect()
    return () => {
      shouldReconnectRef.current = false
      if (reconnectTimerRef.current !== null) {
        window.clearTimeout(reconnectTimerRef.current)
        reconnectTimerRef.current = null
      }
      const ws = wsRef.current
      wsRef.current = null
      if (ws) {
        ws.onclose = null
        ws.close()
      }
      requestResolvers.current.clear()
    }
  }, [connect])

  const runSelection = useCallback(() => {
    const view = cmRef.current?.view
    const requestId = nextRequestId()
    if (!activeFile) {
      return
    }
    let selected = activeFile.code
    let runLabel = `${activeFile.name}:selection`
    if (view) {
      const ranges = view.state.selection.ranges
      if (ranges.length > 0) {
        const primary = ranges[0]
        if (!primary.empty) {
          selected = view.state.doc.sliceString(primary.from, primary.to)
          runLabel = `${activeFile.name}:selection`
          appendConsole({
            ts: Date.now(),
            level: 'info',
            text: `ran selection (${selected.length} chars)`,
          })
        } else {
          const line = view.state.doc.lineAt(primary.head)
          selected = line.text
          runLabel = `${activeFile.name}:line:${line.number}`
        }
      }
    }
    appendCommandConsole(selected)
    sendCommand({ type: 'run_segment', requestId, code: selected, filename: runLabel })
  }, [activeFile, appendCommandConsole, nextRequestId, sendCommand])

  const runFile = useCallback(() => {
    if (!activeFile) {
      return
    }
    appendCommandConsole(activeFile.code)
    sendCommand({ type: 'run_file', requestId: nextRequestId(), code: activeFile.code, filename: activeFile.name })
  }, [activeFile, appendCommandConsole, nextRequestId, sendCommand])

  const resetVm = useCallback(() => {
    appendCommandConsole('reset_vm')
    sendCommand({ type: 'reset_vm', requestId: nextRequestId() })
  }, [appendCommandConsole, nextRequestId, sendCommand])

  const editorKeymap = useMemo(
    () =>
      Prec.highest(
        keymap.of([
          {
            key: 'Mod-Enter',
            run: () => {
              runSelection()
              return true
            },
          },
          {
            key: 'Mod-/',
            run: (view) => toggleComment(view),
          },
        ]),
      ),
    [runSelection],
  )

  const completionExtension = useMemo(() => {
    const localCompletions: Completion[] = [
      ...LUA_KEYWORDS.map((k) => ({ label: k, type: 'keyword' as const })),
      ...LUA_SNIPPETS,
      { label: 'clock', type: 'class' },
      { label: 'metro', type: 'class' },
    ]

    const source = async (context: CompletionContext) => {
      const word = context.matchBefore(/[\w.:]*/)
      if (!word || (word.from === word.to && !context.explicit)) {
        return null
      }

      const raw = word.text
      const lastDot = raw.lastIndexOf('.')
      const lastColon = raw.lastIndexOf(':')
      const lastSep = Math.max(lastDot, lastColon)
      const token = lastSep >= 0 ? raw.slice(lastSep + 1) : raw

      const local = localCompletions.filter((entry) => !token || entry.label.startsWith(token))
      const line = context.state.doc.lineAt(context.pos)
      const runtimeItems = await requestCompletion(context.state.doc.toString(), line.number, context.pos - line.from + 1)

      const runtime = runtimeItems.map<Completion>((item) => ({
        label: item.label,
        type: toCmType(item.kind),
        detail: item.detail,
        apply: item.insertText,
      }))

      const merged = [...local]
      for (const entry of runtime) {
        if (!merged.find((x) => x.label === entry.label)) {
          merged.push(entry)
        }
      }

      return {
        from: word.from,
        options: merged,
        validFor: /[\w.:]*/,
      }
    }

    return autocompletion({ override: [source] })
  }, [requestCompletion])

  const updateActiveFileCode = useCallback((value: string) => {
    setFiles((prev) =>
      prev.map((file) => (file.id === activeFileId ? { ...file, code: value } : file)),
    )
  }, [activeFileId])

  const createNewFile = useCallback(() => {
    const index = fileCounterRef.current
    fileCounterRef.current += 1
    const id = `file-${Date.now()}-${index}`
    const file: EditorFile = {
      id,
      name: `script${index}.lua`,
      code: "-- new file\nprint('new file')\n",
    }
    setFiles((prev) => [...prev, file])
    setActiveFileId(id)
  }, [])

  const closeFile = useCallback((id: string) => {
    setFiles((prev) => {
      if (prev.length === 1) {
        appendConsole({ ts: Date.now(), level: 'info', text: 'at least one file must remain open' })
        return prev
      }
      const idx = prev.findIndex((f) => f.id === id)
      if (idx < 0) {
        return prev
      }
      const next = prev.filter((f) => f.id !== id)
      if (activeFileId === id) {
        const fallback = next[Math.max(0, idx - 1)]
        if (fallback) {
          setActiveFileId(fallback.id)
        }
      }
      return next
    })
  }, [activeFileId, appendConsole])

  const consoleLevelColor = (level: ConsoleLevel) => {
    switch (level) {
      case 'stdout': return 'text-mono-fg'
      case 'stderr': case 'error': return 'text-mono-pink'
      case 'info': return 'text-mono-cyan'
    }
  }

  return (
    <div className="flex flex-col h-screen bg-mono-bg text-mono-fg overflow-hidden">
      {/* Header bar */}
      <div className="shrink-0 flex items-center gap-2.5 px-3 py-2 border-b border-mono-border bg-mono-bg-alt">
        <span className="font-bold text-xl uppercase tracking-widest text-mono-green">oooo</span>
        <span className="text-xs text-mono-muted flex-1">live coding for oooo</span>
        <div className="flex items-center gap-1">
          <button
            className="px-1.5 py-0.5 text-mono-muted hover:text-mono-green hover:bg-mono-border active:text-mono-green active:scale-90 bg-transparent border-none cursor-pointer text-sm transition-transform duration-100"
            title="Reset VM"
            onClick={resetVm}
          >
            <FontAwesomeIcon icon={faRotateRight} />
          </button>
          <button
            className="px-1.5 py-0.5 text-mono-muted hover:text-mono-pink hover:bg-mono-border active:text-mono-pink active:scale-90 bg-transparent border-none cursor-pointer text-sm transition-transform duration-100"
            title="Clear Console"
            onClick={() => {
              setConsoleEntries([])
              setExpandedCommandIds(new Set())
            }}
          >
            <FontAwesomeIcon icon={faEraser} />
          </button>
        </div>
        <span className={`px-2 py-0.5 text-xs font-bold uppercase tracking-wide ${CONNECTION_STYLES[connection]}`}>
          {connection}
        </span>
      </div>

      {/* Tab bar */}
      <div className="shrink-0 flex flex-nowrap border-b border-mono-border bg-mono-bg-alt overflow-x-auto">
        {files.map((file) => (
          <button
            key={file.id}
            className={`flex items-center gap-1.5 px-3 py-1.5 border-none border-b-2 bg-transparent text-[13px] cursor-pointer whitespace-nowrap font-[inherit] ${
              file.id === activeFileId
                ? 'text-mono-fg border-b-mono-green bg-mono-bg-hover border-b-2 border-solid border-t-0 border-x-0'
                : 'text-mono-muted border-b-transparent border-b-2 border-solid border-t-0 border-x-0 hover:text-mono-fg hover:bg-mono-border/10'
            }`}
            onClick={() => setActiveFileId(file.id)}
          >
            {file.name}
            <span
              className="inline-flex items-center justify-center w-4 h-4 text-[10px] border-none bg-transparent text-inherit cursor-pointer opacity-50 hover:opacity-100 hover:text-mono-pink p-0"
              onClick={(e) => {
                e.stopPropagation()
                closeFile(file.id)
              }}
            >
              <FontAwesomeIcon icon={faXmark} />
            </span>
          </button>
        ))}
        <button
          className="flex items-center px-2.5 py-1.5 border-none border-b-2 border-b-transparent border-solid border-t-0 border-x-0 bg-transparent text-mono-muted text-xs cursor-pointer font-[inherit] hover:text-mono-green"
          onClick={createNewFile}
          title="New file"
        >
          <FontAwesomeIcon icon={faPlus} />
        </button>
      </div>

      {/* Run bar */}
      <div className="shrink-0 flex items-center gap-1.5 px-3 py-1 border-b border-mono-border">
        <button
          className="flex items-center gap-1.5 px-3 py-1 bg-mono-green text-mono-bg font-bold text-xs uppercase tracking-wide border-none cursor-pointer hover:bg-mono-green-bright active:brightness-85"
          onClick={runSelection}
        >
          <FontAwesomeIcon icon={faPlay} size="xs" />
          Run Selection
        </button>
        <button
          className="flex items-center gap-1.5 px-3 py-1 bg-mono-border text-mono-fg font-bold text-xs uppercase tracking-wide border border-mono-muted cursor-pointer hover:bg-mono-bg-hover active:brightness-85"
          onClick={runFile}
        >
          <FontAwesomeIcon icon={faPlay} size="xs" />
          Run File
        </button>
      </div>

      {/* Editor + Console side-by-side */}
      <div className="flex-1 min-h-0 flex flex-row overflow-hidden">
        {/* Editor */}
        <div className="flex-1 min-w-0 flex flex-col editor-area">
          <CodeMirror
            ref={cmRef}
            key={activeFile?.id}
            value={activeFile?.code ?? ''}
            height="100%"
            extensions={[
              StreamLanguage.define(lua),
              completionExtension,
              editorKeymap,
              EditorView.theme({
                '&': { height: '100%' },
                '.cm-scroller': { overflow: 'auto' },
              }),
            ]}
            onChange={(value) => updateActiveFileCode(value)}
            theme={monokai}
            basicSetup={{
              lineNumbers: true,
              bracketMatching: true,
              autocompletion: true,
            }}
          />
        </div>

        {/* Console toggle + panel (right side) */}
        <div className="shrink-0 flex flex-row h-full">
          <button
            className="flex items-center justify-center gap-1.5 px-1 py-2 border-l border-mono-border border-solid border-r-0 border-y-0 bg-mono-bg-alt text-mono-muted text-xs cursor-pointer font-[inherit] hover:text-mono-fg hover:bg-mono-bg-hover"
            style={{ writingMode: 'vertical-rl' }}
            onClick={() => setConsoleOpen((v) => !v)}
          >
            <FontAwesomeIcon icon={faTerminal} size="xs" />
            Console
            <FontAwesomeIcon icon={consoleOpen ? faChevronRight : faChevronLeft} size="xs" />
          </button>
          <div
            className={`bg-mono-bg-alt overflow-hidden transition-[width] duration-150 ease-out border-l border-mono-border ${consoleOpen ? 'w-[350px]' : 'w-0 border-l-0'}`}
          >
            <div ref={consoleScrollRef} className="h-full overflow-y-auto px-3 py-1 console-scroll min-w-[350px]">
              {consoleEntries.map((entry, idx) => (
                <div
                  key={`${entry.id}_${idx}`}
                  className={`grid grid-cols-[92px_1fr] gap-2.5 text-[13px] leading-[1.45] py-1 border-b border-mono-border ${consoleLevelColor(entry.level)}`}
                >
                  <span className="text-mono-muted">{new Date(entry.ts).toLocaleTimeString()}</span>
                  {entry.type === 'command' ? (
                    (() => {
                      const lines = entry.text.split('\n')
                      const isMulti = lines.length > 1
                      const expanded = expandedCommandIds.has(entry.id)
                      const preview = lines[0] ?? ''
                      return (
                        <div className="flex flex-col gap-1">
                          <button
                            type="button"
                            className="flex items-center gap-1.5 bg-transparent border-none text-left p-0 m-0 font-mono text-[12px] leading-[1.45] text-mono-green cursor-pointer"
                            onClick={() => {
                              if (!isMulti) return
                              setExpandedCommandIds((prev) => {
                                const next = new Set(prev)
                                if (next.has(entry.id)) next.delete(entry.id)
                                else next.add(entry.id)
                                return next
                              })
                            }}
                          >
                            <FontAwesomeIcon icon={isMulti && expanded ? faChevronDown : faChevronRight} size="xs" />
                            <span className="whitespace-pre-wrap break-words">{`> ${preview}`}</span>
                            {isMulti && !expanded ? (
                              <span className="text-mono-muted text-[11px]">{`(+${lines.length - 1} lines)`}</span>
                            ) : null}
                          </button>
                          {isMulti && expanded ? (
                            <pre className="m-0 pl-5 whitespace-pre-wrap break-words font-mono text-[12px] leading-[1.45] text-mono-fg">
                              {entry.text}
                            </pre>
                          ) : null}
                        </div>
                      )
                    })()
                  ) : (
                    <span>{entry.text}</span>
                  )}
                </div>
              ))}
            </div>
          </div>
        </div>
      </div>
    </div>
  )
}

export default App
