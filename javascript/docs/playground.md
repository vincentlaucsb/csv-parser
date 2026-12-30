---
hide-toc: true
---

# Quail CSV playground

```{raw} html
<div class="lab-intro">
  <p>Edit a sample or open a small UTF-8 file. Quail CSV runs entirely in your browser. Your data stays on this device.</p>
  <div class="quail-art"><img src="_static/quail.webp" width="100" height="100" alt=""></div>
</div>
<div id="csv-lab">
  <div class="lab-toolbar">
    <label>Example
      <select id="example">
        <option value="quail">Quail sightings</option>
        <option value="types">Typing modes</option>
        <option value="cities">City visits</option>
        <option value="ids">Leading zeros</option>
        <option value="notes">Multiline notes</option>
        <option value="tsv">Tab-separated</option>
        <option value="custom" disabled>Custom input</option>
      </select>
    </label>
    <label>Delimiter
      <select id="delimiter">
        <option value=",">Comma (,)</option>
        <option value=";">Semicolon (;)</option>
        <option value="tab">Tab</option>
        <option value="|">Pipe (|)</option>
      </select>
    </label>
    <label>Quote
      <select id="quote"><option value="&quot;">Double (")</option><option value="'">Single (')</option></select>
    </label>
    <label class="check"><input type="checkbox" id="header" checked>Header row</label>
    <label>Dynamic typing
      <select id="typing">
        <option value="off">Strings only</option>
        <option value="native" selected>Quail CSV rules</option>
        <option value="papaparse">Papa Parse rules</option>
        <option value="custom">Custom</option>
      </select>
    </label>
  </div>
  <fieldset id="policy" hidden>
    <legend>Custom typing</legend>
    <div class="lab-toolbar">
      <label class="check"><input type="checkbox" id="numbers" checked>Numbers</label>
      <label>Large integers
        <select id="large">
          <option value="string">String</option>
          <option value="bigint">BigInt</option>
          <option value="number">Number (lossy)</option>
        </select>
      </label>
      <label class="check"><input type="checkbox" id="zeros">Preserve leading zeros</label>
      <label class="check"><input type="checkbox" id="hex" checked>Hexadecimal</label>
    </div>
    <div class="lab-toolbar">
      <label class="check"><input type="checkbox" id="booleans" checked>Booleans</label>
      <label class="check"><input type="checkbox" id="dates" checked>Dates</label>
      <label>Empty fields
        <select id="empty"><option value="null">Null</option><option value="string">String</option></select>
      </label>
    </div>
  </fieldset>
  <div class="lab-panel">
    <div class="lab-bar">
      <label for="source">CSV input</label>
      <div>
        <input type="file" id="file" accept=".csv,.tsv,.txt" hidden>
        <button id="open" type="button">Open file</button>
        <button id="reset" type="button">Reset</button>
      </div>
    </div>
    <textarea id="source" rows="6" autocomplete="off" autocapitalize="off" spellcheck="false" wrap="off" aria-describedby="limits"></textarea>
  </div>
  <div class="lab-status" role="status" id="status">Loading WebAssembly…</div>
  <div class="lab-panel">
    <div class="lab-bar">
      <div role="group" aria-label="Result format" id="formats">
        <button type="button" aria-pressed="true">Table</button>
        <button type="button" aria-pressed="false">JSON</button>
        <button type="button" aria-pressed="false">CSV output</button>
      </div>
      <button id="copy" type="button" disabled>Copy JSON</button>
    </div>
    <div class="lab-result" id="output" tabindex="0" aria-label="Parsed output" role="region"></div>
  </div>
  <p id="limits">Up to 256 KiB of input. The table shows up to 100 rows and 30 columns. Copy uses the full result. BigInts show an n suffix in the table and become decimal strings in JSON.</p>
  <details>
    <summary>JavaScript for these settings</summary>
    <pre id="snippet"></pre>
  </details>
  <noscript>Enable JavaScript to run the playground.</noscript>
</div>
<script type="module" src="_static/playground.js"></script>
```

Got a bigger file? <a href="../web-viewer/">Open it in the CSV viewer and editor</a>.

Choose **Typing modes** to compare [Quail CSV and Papa Parse rules](typing.md).
**Header row** uses the first record as object keys. The CSV output
uses the [writer](io.md), so quoting, number formatting and line endings
may change.
