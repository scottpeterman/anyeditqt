// Name the rules whose next state ace works out in JavaScript.
// node add_hooks.js            (rewrites grammars.json; safe to run again)
//
// export_modes.js writes such a rule's regex and token and loses its onMatch.
// For most that costs a colour. For these it cost the way out of the state: a
// YAML "run: |" and a fenced block in Markdown never ended, and the rest of the
// file was one long string. Each gets a "hook" name, and tokenizer.h has the
// same few lines of logic in C++ under that name (Tokenizer::runHook).
const fs = require('fs'), path = require('path');
const file = path.join(__dirname, 'grammars.json');
const g = JSON.parse(fs.readFileSync(file, 'utf8'));

const hooks = [
  // mode, states (null: any), regex of the rule, hook
  ['yaml', ['start'], r => r.startsWith('[|>]'), 'yaml-open'],
  ['yaml', ['mlStringPre'], r => r === '^ *', 'yaml-first'],
  ['yaml', ['mlString'], r => r === '^ *', 'yaml-line'],
  ['markdown', null, r => r.startsWith('^\\s*(```+'), 'fence-open'],
  ['markdown', ['githubblock'], r => r === '.*', 'fence-line'],
];

for (const [mode, states, match, hook] of hooks) {
  let n = 0;
  for (const st of states || Object.keys(g[mode]))
    for (const rule of g[mode][st])
      if (rule.regex != null && match(rule.regex)) { rule.hook = hook; ++n; }
  if (!n) { console.error(`no rule for ${hook} in ${mode}: ace has changed it`); process.exit(1); }
  console.log(`${hook.padEnd(12)} ${mode}: ${n}`);
}
fs.writeFileSync(file, JSON.stringify(g));
