// =============================================================================
//  AureaMCP — a documentação de plugins do Aurea para os agentes (07/12/2026).
//  Grátis: qualquer agente conectado lê. O conteúdo vem de docs/plugins
//  (build_plugin_docs.py gera plugin_docs_data.js).
//
//  Três portas para o mesmo texto:
//    · ferramenta plugin_docs (topic / example / query);
//    · recursos aurea-plugins://...;
//    · prompt aurea_plugin_create (a pessoa descreve a ideia, o agente faz tudo).
// =============================================================================
import { DOCS, EXAMPLES } from "./plugin_docs_data.js";

const PAGE = 48_000;

/** "## 4. The shader interface" → seção "4"; sem número, "s<posição>". */
function split(text) {
  const out = [];
  let cur = { id: "0", title: "Introduction", lines: [] };
  let fence = false, n = 0;
  for (const line of text.split("\n")) {
    if (line.startsWith("```")) fence = !fence;
    const m = fence ? null : /^## (.+)$/.exec(line);
    if (m) {
      out.push(cur);
      n++;
      cur = { id: /^(\d+)\./.exec(m[1])?.[1] ?? `s${n}`, title: m[1], lines: [line] };
    } else cur.lines.push(line);
  }
  out.push(cur);
  return out.map(({ id, title, lines }) => ({ id, title, text: lines.join("\n").trim() })).filter((s) => s.text);
}
const SECTIONS = Object.fromEntries(Object.entries(DOCS).map(([k, d]) => [k, split(d.text)]));

export const PLUGIN_QUICKSTART = `# Create an Aurea plugin and install it yourself

The person describes an idea; you write the files and install them with install_plugin. They never touch a file. Do not ask them to copy, zip or download anything.

1. Pick the kind: "shader" (a GLSL effect), "shader3d" (an effect that sees the 3D camera), "stack" (a look made of built-in effects, no GLSL), "panel" (buttons, tabs and a JavaScript script that edits the project), "audio" (a DSP graph), "compute" (a GPU simulation).
2. Read what that kind needs: plugin_docs {"topic":"guide/3"} (plugin.json), "guide/4" (shader), "guide/5" (stack), "guide/14" (panels and scripts), "v3" (curves, gradients, history, sound), "audio", "guide/16" (compute). Open the closest example: plugin_docs {"example":"rgb-wave"}.
3. Call install_plugin {"files":[{"path":"plugin.json","text":"..."},{"path":"effect.frag","text":"..."}]}. Aurea validates the package, compiles the shader on the device and draws a test frame. On an error it answers with the file and line: fix it and call again (same id and same version replace the previous try).
4. Show it working: add_effect with type "plugin.<id>" on a layer, then render_frame and look at the result. A panel plugin appears in the editor's plugin menu or where "placement" says.
5. Tell the person the plugin's name and where it is (Effects → Plugins), and offer to adjust it.

Smallest working plugin:

plugin.json
{"aureaPlugin":1,"id":"com.mcp.warmth","version":"1.0.0","author":"Me","name":{"pt-BR":"Calor","en":"Warmth"},"category":"Color","kind":"shader","params":[{"id":"amount","type":"float","label":{"pt-BR":"Quantidade","en":"Amount"},"default":0.5,"min":0,"max":1}],"passes":[{"shader":"warmth.frag"}]}

warmth.frag
vec4 aurea_main(vec2 uv) {
    vec4 c = texture(aurea_source, uv);
    return vec4(c.rgb * mix(vec3(1.0), vec3(1.15, 1.0, 0.82), amount), c.a);
}

Rules that save a round trip:
- Write only aurea_main; never #version, uniforms or main. Colors are linear RGB with premultiplied alpha.
- uv (0,0) is the top-left. Lengths in layer px go through aurea_px_to_uv. If the effect draws outside the layer, declare "margin".
- Every param needs default inside min..max. Param ids cannot be GLSL words or uv, time, source, texture, mix.
- The test frame must take under 1 second at 256x256: keep loops short.
- Names and labels: give at least pt-BR and en (also es, ru, hi, id, ar, zh-Hans when you can). Use a new id such as com.mcp.<name>.
- Plugins that ask for internet, clipboard or files install with those permissions OFF. Tell the person to turn them on in Effects → Plugins: install and manage. Do not ask for a permission the idea does not need.
- You can replace, read or remove only plugins installed through AureaMCP.`;

export const PLUGIN_DOCS_TOOL = {
  name: "plugin_docs",
  title: "Aurea plugin documentation",
  description: "The full documentation to create Aurea plugins: effects (GLSL), 3D effects, looks, panels with JavaScript, audio and GPU simulation. Call it with no arguments first: it returns how to create a plugin and install it yourself with install_plugin, plus the index. topic reads a document or section (\"guide/4\"), example returns the source of a working plugin, query searches everything.",
  inputSchema: {
    type: "object", additionalProperties: false,
    properties: {
      topic: { type: "string", maxLength: 40, description: "A document (guide, v3, audio, guia, v3-pt) or one section, e.g. \"guide/14\"." },
      example: { type: "string", maxLength: 60, description: `One of: ${Object.keys(EXAMPLES).join(", ")}.` },
      query: { type: "string", maxLength: 120, description: "Words to find in the documentation and examples." },
      offset: { type: "integer", minimum: 0, description: "Continue a long text from this character." },
    },
  },
  annotations: { readOnlyHint: true, destructiveHint: false, openWorldHint: false },
};

const result = (text, isError = false) => ({ content: [{ type: "text", text }], ...(isError ? { isError: true } : {}) });

function page(text, offset = 0) {
  const at = Number.isInteger(offset) && offset > 0 ? offset : 0;
  const part = text.slice(at, at + PAGE);
  return at + PAGE < text.length ? `${part}\n\n[${text.length - at - PAGE} more characters: call again with offset ${at + PAGE}]` : part;
}

function index() {
  const docs = Object.entries(SECTIONS).map(([k, list]) => `${k}: ${DOCS[k].title}\n` + list.map((s) => `  ${k}/${s.id}  ${s.title}`).join("\n"));
  return `## Documentation index (topic)\n${docs.join("\n")}\n\n## Examples (example)\n${Object.keys(EXAMPLES).join(", ")}`;
}

function exampleText(name) {
  const e = Object.hasOwn(EXAMPLES, name) ? EXAMPLES[name] : null;
  if (!e) return null;
  const binary = Object.entries(e.binary).map(([f, n]) => `\n### ${f} (binary, ${n} bytes, not shown)`).join("");
  return `# Example ${name}\n` + Object.entries(e.files).map(([f, t]) => `\n### ${f}\n${t.trim()}\n`).join("") + binary;
}

function topicText(topic) {
  const [doc, section] = topic.split("/");
  if (!Object.hasOwn(SECTIONS, doc)) return null;
  if (!section) return DOCS[doc].text;
  return SECTIONS[doc].find((s) => s.id === section)?.text ?? null;
}

function search(query) {
  const words = query.toLowerCase().split(/\s+/).filter((w) => w.length > 1).slice(0, 8);
  if (!words.length) return [];
  const hits = [];
  const add = (where, text) => {
    const low = text.toLowerCase();
    if (!words.every((w) => low.includes(w))) return;
    const score = words.reduce((n, w) => n + low.split(w).length - 1, 0) / Math.sqrt(text.length);
    const lines = text.split("\n").filter((l) => words.some((w) => l.toLowerCase().includes(w))).slice(0, 4).map((l) => "    " + l.trim().slice(0, 220));
    hits.push({ score, text: `${where}\n${lines.join("\n")}` });
  };
  for (const [k, list] of Object.entries(SECTIONS)) for (const s of list) add(`topic ${k}/${s.id}  ${s.title}`, s.text);
  for (const k of Object.keys(EXAMPLES)) add(`example ${k}`, exampleText(k));
  return hits.sort((a, b) => b.score - a.score).slice(0, 10).map((h) => h.text);
}

export function callPluginDocs(args = {}) {
  const str = (v) => (typeof v === "string" ? v.trim() : "");
  const topic = str(args.topic), example = str(args.example), query = str(args.query).slice(0, 120);
  if (example) {
    const t = exampleText(example);
    return t ? result(page(t, args.offset)) : result(`No example "${example.slice(0, 60)}". Examples: ${Object.keys(EXAMPLES).join(", ")}.`, true);
  }
  if (topic) {
    const t = topicText(topic);
    return t ? result(page(t, args.offset)) : result(`No topic "${topic.slice(0, 40)}".\n\n${index()}`, true);
  }
  if (query) {
    const hits = search(query);
    return result(hits.length ? hits.join("\n\n") : `Nothing found for "${query}".\n\n${index()}`);
  }
  return result(`${PLUGIN_QUICKSTART}\n\n${index()}`);
}

// --- recursos e prompt ----------------------------------------------------------------
const SCHEME = "aurea-plugins://";

export const PLUGIN_RESOURCES = [
  { uri: `${SCHEME}quickstart`, name: "aurea-plugin-quickstart", title: "Create an Aurea plugin and install it", mimeType: "text/markdown" },
  ...Object.entries(DOCS).map(([k, d]) => ({ uri: `${SCHEME}${k}`, name: `aurea-plugin-${k}`, title: d.title, mimeType: "text/markdown" })),
  ...Object.keys(EXAMPLES).map((k) => ({ uri: `${SCHEME}example/${k}`, name: `aurea-plugin-example-${k}`, title: `Plugin example: ${k}`, mimeType: "text/markdown" })),
];

export const isPluginUri = (uri) => uri.startsWith(SCHEME);

export function readPluginResource(uri) {
  const key = uri.slice(SCHEME.length);
  const text = key === "quickstart" ? PLUGIN_QUICKSTART : key.startsWith("example/") ? exampleText(key.slice(8)) : topicText(key);
  return text ? { uri, mimeType: "text/markdown", text } : null;
}

export const PLUGIN_PROMPT = {
  name: "aurea_plugin_create", title: "Create an Aurea plugin",
  description: "Describe an idea; the agent writes the whole plugin and installs it in Aurea.",
  arguments: [{ name: "idea", description: "What the plugin should do.", required: true }],
};

export function getPluginPrompt(args = {}) {
  const idea = String(args.idea ?? "").slice(0, 8000);
  return { description: PLUGIN_PROMPT.description, messages: [{ role: "user", content: { type: "text",
    text: `Create this Aurea plugin, install it with install_plugin, test it and tell me where it is:\n\n${idea || "(ask me what the plugin should do)"}\n\n${PLUGIN_QUICKSTART}` } }] };
}
