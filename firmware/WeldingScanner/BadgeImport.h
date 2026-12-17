#pragma once

static const char BADGE_IMPORT_JS[] PROGMEM = R"BADGEJS(
'use strict';
(() => {
  const form = document.getElementById('badge-form');
  const result = document.getElementById('badge-result');
  const limit = 2 * 1024 * 1024;
  const ns = 'http://schemas.openxmlformats.org/spreadsheetml/2006/main';
  const relNs = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships';

  function crc32(bytes) {
    let crc = 0xffffffff;
    for (const byte of bytes) {
      crc ^= byte;
      for (let bit = 0; bit < 8; bit++)
        crc = (crc >>> 1) ^ (0xedb88320 & -(crc & 1));
    }
    return (crc ^ 0xffffffff) >>> 0;
  }

  function zipEntries(buffer) {
    const bytes = new Uint8Array(buffer);
    const view = new DataView(buffer);
    const u16 = at => view.getUint16(at, true);
    const u32 = at => view.getUint32(at, true);
    let end = -1;
    for (let i = bytes.length - 22; i >= Math.max(0, bytes.length - 65557); i--) {
      if (u32(i) === 0x06054b50 && i + 22 + u16(i + 20) === bytes.length) {
        end = i;
        break;
      }
    }
    if (end < 0 || u16(end + 4) || u16(end + 6) ||
        u16(end + 8) !== u16(end + 10) || u16(end + 10) > 1024)
      throw new Error('Unsupported or invalid Excel ZIP archive.');
    const start = u32(end + 16), size = u32(end + 12);
    if (start + size !== end) throw new Error('Invalid Excel directory.');
    const entries = new Map(), decoder = new TextDecoder('utf-8', {fatal: true});
    let at = start;
    for (let i = 0; i < u16(end + 10); i++) {
      if (at + 46 > end || u32(at) !== 0x02014b50) throw new Error('Invalid Excel directory entry.');
      const flags = u16(at + 8), method = u16(at + 10);
      const compressed = u32(at + 20), length = u32(at + 24);
      const nameLength = u16(at + 28), extra = u16(at + 30), comment = u16(at + 32);
      const next = at + 46 + nameLength + extra + comment;
      if (next > end || flags & 1 || (method !== 0 && method !== 8) ||
          length > limit || compressed > limit)
        throw new Error('Unsupported or oversized Excel entry.');
      const name = decoder.decode(bytes.subarray(at + 46, at + 46 + nameLength));
      if (entries.has(name)) throw new Error('Duplicate Excel archive entry.');
      entries.set(name, {flags, method, compressed, length, crc: u32(at + 16), offset: u32(at + 42)});
      at = next;
    }
    if (at !== end) throw new Error('Invalid Excel directory length.');
    return async name => {
      const entry = entries.get(name);
      if (!entry) throw new Error('Excel is missing ' + name);
      const pos = entry.offset;
      if (pos + 30 > start || u32(pos) !== 0x04034b50 ||
          u16(pos + 6) !== entry.flags || u16(pos + 8) !== entry.method)
        throw new Error('Invalid Excel file entry.');
      const begin = pos + 30 + u16(pos + 26) + u16(pos + 28);
      if (begin + entry.compressed > start) throw new Error('Incomplete Excel file entry.');
      let output;
      const part = bytes.subarray(begin, begin + entry.compressed);
      if (entry.method === 0) {
        output = part;
      } else {
        if (typeof DecompressionStream === 'undefined')
          throw new Error('Use an up-to-date browser that supports Excel decompression.');
        const reader = new Blob([part]).stream()
          .pipeThrough(new DecompressionStream('deflate-raw')).getReader();
        const chunks = [];
        let total = 0;
        for (;;) {
          const item = await reader.read();
          if (item.done) break;
          total += item.value.length;
          if (total > entry.length || total > limit) {
            await reader.cancel();
            throw new Error('Excel entry exceeds its declared size.');
          }
          chunks.push(item.value);
        }
        output = new Uint8Array(total);
        let offset = 0;
        for (const chunk of chunks) { output.set(chunk, offset); offset += chunk.length; }
      }
      if (output.length !== entry.length || crc32(output) !== entry.crc)
        throw new Error('Excel entry failed its integrity check.');
      return decoder.decode(output);
    };
  }

  function xml(text) {
    if (/<!DOCTYPE/i.test(text)) throw new Error('Excel XML contains a document type.');
    const doc = new DOMParser().parseFromString(text, 'application/xml');
    if (doc.getElementsByTagName('parsererror').length) throw new Error('Invalid Excel XML.');
    return doc;
  }
  const elements = (node, name) => Array.from(node.getElementsByTagNameNS(ns, name));
  const nameKey = name => name.trim().replace(/[a-z]/g, c => c.toUpperCase());
  const add = (map, key, value) => {
    if (!map.has(key)) map.set(key, new Set());
    map.get(key).add(value);
  };

  async function readWorkbook(file) {
    if (!file || file.size === 0 || file.size > limit)
      throw new Error('Select an Excel file no larger than 2 MiB.');
    const read = zipEntries(await file.arrayBuffer());
    const workbook = xml(await read('xl/workbook.xml'));
    const sheets = elements(workbook, 'sheet').filter(s => s.getAttribute('name') === 'Asiaflex');
    if (sheets.length !== 1) throw new Error('Excel must contain one Asiaflex sheet.');
    const id = sheets[0].getAttributeNS(relNs, 'id');
    const relationships = xml(await read('xl/_rels/workbook.xml.rels'));
    const rels = Array.from(relationships.getElementsByTagNameNS(
      'http://schemas.openxmlformats.org/package/2006/relationships', 'Relationship'
    )).filter(r => r.getAttribute('Id') === id);
    if (rels.length !== 1 || rels[0].getAttribute('TargetMode') === 'External')
      throw new Error('Invalid Asiaflex worksheet reference.');
    let target = rels[0].getAttribute('Target');
    if (target.startsWith('/')) target = target.slice(1);
    else target = 'xl/' + target;
    if (!/^xl\/worksheets\/[A-Za-z0-9_.-]+\.xml$/.test(target))
      throw new Error('Unsupported Asiaflex worksheet path.');
    const strings = elements(xml(await read('xl/sharedStrings.xml')), 'si')
      .map(si => elements(si, 't').map(t => t.textContent).join(''));
    const sheet = xml(await read(target));
    const rows = elements(sheet, 'row');
    if (!rows.length || rows.length > 10000) throw new Error('Invalid worksheet row count.');
    function cells(row) {
      const values = {};
      for (const cell of elements(row, 'c')) {
        const ref = cell.getAttribute('r') || '';
        const match = /^([A-Z]+)[1-9][0-9]*$/.exec(ref);
        if (!match || Object.hasOwn(values, match[1])) throw new Error('Invalid worksheet cell.');
        const type = cell.getAttribute('t') || 'n';
        const value = elements(cell, 'v')[0];
        let text = value ? value.textContent : '';
        if (elements(cell, 'f').length) text = '';
        else if (type === 's') {
          if (!/^[0-9]+$/.test(text) || Number(text) >= strings.length)
            throw new Error('Invalid shared string index.');
          text = strings[Number(text)];
        } else if (type === 'inlineStr') {
          text = elements(cell, 't').map(t => t.textContent).join('');
        } else if (type !== 'str') text = '';
        values[match[1]] = text;
      }
      return values;
    }
    const header = cells(rows[0]), columns = {};
    for (const [col, value] of Object.entries(header)) {
      if (Object.hasOwn(columns, value)) throw new Error('Duplicate worksheet header.');
      columns[value] = col;
    }
    for (const heading of ['EMPLOYEE_ID', 'Name', 'Badge Number (HEX)', 'Status'])
      if (!columns[heading]) throw new Error('Missing worksheet column: ' + heading);
    const records = rows.slice(1).map(row => {
      const rowCells = cells(row);
      const get = heading => (rowCells[columns[heading]] || '').trim();
      const hex = get('Badge Number (HEX)').toUpperCase();
      return {id: get('EMPLOYEE_ID'), name: get('Name'), status: get('Status').toUpperCase(),
              uid: /^00000000[0-9A-F]{8}$/.test(hex) ? hex.slice(8) : ''};
    });
    const owners = new Map(), names = new Map(), employeeNames = new Map();
    for (const record of records) {
      if (record.uid) add(owners, record.uid, record.id);
      if (record.status === 'ACTIVE') {
        add(names, nameKey(record.name), record.id);
        add(employeeNames, record.id, nameKey(record.name));
      }
    }
    const mappings = new Map(), skipped = [];
    let inactive = 0;
    for (const r of records) {
      if (r.status !== 'ACTIVE') { inactive++; continue; }
      let reason = '';
      if (!r.id) reason = 'missing employee ID';
      else if (!r.name || r.name.length > 80 || !/^[\x20-\x7e]+$/.test(r.name))
        reason = 'unsupported name';
      else if (!r.uid) reason = 'missing or invalid HEX badge';
      else if (owners.get(r.uid).size !== 1) reason = 'UID shared by employees';
      else if (names.get(nameKey(r.name)).size !== 1 || employeeNames.get(r.id).size !== 1)
        reason = 'ambiguous employee name or ID';
      if (reason) skipped.push((r.id || '(no employee ID)') + ': ' + reason);
      else mappings.set(r.uid, {uid: r.uid, name: r.name});
    }
    if (!mappings.size) throw new Error('No usable active badge records found.');
    if (mappings.size > 512) throw new Error('More than 512 badge mappings are not supported.');
    return {mappings: Array.from(mappings.values()), skipped, inactive};
  }

  form.addEventListener('submit', async event => {
    event.preventDefault();
    const button = form.querySelector('button');
    button.disabled = true;
    result.textContent = 'Reading workbook...';
    try {
      const parsed = await readWorkbook(form.elements.file.files[0]);
      const summary = parsed.mappings.length + ' card(s) ready; ' + parsed.inactive +
        ' inactive or unmarked row(s) skipped; ' + parsed.skipped.length + ' problematic active row(s) skipped.';
      result.textContent = summary + (parsed.skipped.length ? '\n' + parsed.skipped.join('\n') : '');
      if (!confirm(summary + '\nReplace all existing spreadsheet mappings?')) return;
      const data = new FormData();
      data.append('confirm', 'IMPORT');
      data.append('file', new Blob([JSON.stringify(parsed.mappings)], {type: 'application/json'}), 'badges.json');
      const response = await fetch(form.action, {method: 'POST', body: data, credentials: 'same-origin'});
      const message = await response.text();
      if (!response.ok) throw new Error(message);
      result.textContent += '\nSaved on scanner.';
    } catch (error) {
      result.textContent = 'Import failed: ' + error.message;
    } finally {
      button.disabled = false;
    }
  });
})();
)BADGEJS";
