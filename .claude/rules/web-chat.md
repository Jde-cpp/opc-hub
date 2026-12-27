---
paths:
  - "**/shared/chat/**"
---

# The assistant's panel

The navbar's Assistant button, `spa/control/src/lib/shared/chat/chat-button.ts`, is there only where the environment has `chat`
(docs/chat/spec.md), which the opc site takes from `config.json`, and it is all of the assistant that loads with the site.  Its
first press imports `chat-panel.ts`, and with it `chat-session.ts`, `chat-client.ts`, `chat-events.ts` and `chat-markdown.ts`, a
chunk of their own, and creates the panel in a CDK overlay over the routed page.  Never import one of those five statically from a
file `main` reaches (`import type` is fine), and none is exported from the barrel.  `marked` is imported in `chat-markdown.ts`
alone, dynamically, as the help page imports it.  An answer is a model's text, not the site's own:  it goes through
`chatMarkdown`'s renderer, which drops raw HTML and images and keeps a link only to a route or to the environment's
`repository`, and is bound to `innerHTML` as a string, never through `bypassSecurityTrustHtml`.  The panel's sheet is not
encapsulated, since an answer's elements are marked's, so every rule in it sits under `chat-panel`.  Its box is a signal
form's field, emptied with the field's `reset( value )`:  a `set` on the model alone leaves the box as typed where nothing was
drawn since the last key.  A spec opens the panel through `ChatButton` over a stubbed `fetch`, after `await import(
'./chat-panel' )`, so the press waits a turn and not a read of the disk, stubs `requestAnimationFrame`, which paces a growing
answer, and runs `axe-core`, a devDependency `jde-spa.sh` installs, over the open panel with `color-contrast` off, jsdom laying
nothing out.