// Feed the production rail a native snapshot. Only its DOM and postMessage boundary are stubs.
import {readFileSync} from "node:fs";
import {pathToFileURL} from "node:url";
class Element {
  constructor(tag) {
    this.tag = tag;
    this.dataset = {};
    this.attributes = new Map();
    this.style = {};
    this.children = [];
    this.clientWidth = 720;
  }
  setAttribute(name, value) {
    this.attributes.set(name, String(value));
    if (name.startsWith("data-"))
      this.dataset[name.slice(5).replace(/-([a-z])/g, (_, c)=>c.toUpperCase())] = value;
  }
  getAttribute(name) { return this.attributes.get(name) ?? null; }
  removeAttribute() {}
  append(node) { this.children.push(node); }
  appendChild(node) { this.append(node); return node; }
  replaceChildren() { this.children = []; }
  set innerHTML(markup) {
    this.replaceChildren();
    if (/<canvas\b/.test(markup)) this.append(new Element("canvas"));
  }
  querySelector(tag) { return this.flatten().find(node=>node.tag === tag) ?? null; }
  getContext(kind) { return this.tag === "canvas" && kind === "2d" ? {} : null; }
  setPointerCapture() {}
  getBoundingClientRect() { return {left:0, top:0, width:this.clientWidth, height:58}; }
  flatten() { return [this, ...this.children.flatMap(n=>n.flatten())]; }
}
const rail = new Element("rail"), actor = new Element("actor");
let sent = [];
globalThis.document = {
  body: new Element("body"),
  querySelector: name=>name === "#atlas-rail" ? rail : actor,
  querySelectorAll: ()=>[],
  createElement: tag=>new Element(tag),
  createElementNS: (_, tag)=>new Element(tag)
};
globalThis.ResizeObserver = class { observe(){} };
globalThis.window = {
  pgnAuditProject: ()=>{},
  chrome: {webview:{postMessage: message=>sent.push(JSON.parse(message))}}
};
await import(pathToFileURL(process.argv[2]).href);
const results = JSON.parse(readFileSync(0,"utf8")).map(atlas=>{
  sent = [];
  window.pgnAuditProject({__atlas:atlas});
  const all = rail.flatten();
  const ticks = all.map(el=>el.dataset.ticketTick).filter(Boolean);
  for (const target of all.filter(el=>el.tag === "ellipse")) {
    const event = {
      button:0, pointerId:1, target,
      clientX:Number(target.getAttribute("cx")),
      clientY:Number(target.getAttribute("cy")),
    };
    rail.onpointerdown(event);
    rail.onpointerup(event);
  }
  return {ticks, sent, ...rail.dataset};
});
process.stdout.write(JSON.stringify(results));
