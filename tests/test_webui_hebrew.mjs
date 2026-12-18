// Legacy WebUI Hebrew: locale choice, direction, placeholders and user data.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { installFakeDom } from './webui_fake_dom.mjs';
installFakeDom();
const i18n = await import('../android-app/src/i18n.js');
assert.ok(i18n.SUPPORTED_LANGUAGES.some(x => x.code === 'he'));
assert.deepEqual(Object.keys(i18n.TRANSLATIONS.he).sort(), Object.keys(i18n.TRANSLATIONS.en).sort());
const input = document.createElement('input');
input.setAttribute('data-i18n-placeholder', 'dev_inputs_name_ph');
input.value = 'HDMI 1 / כניסה';
document.body.appendChild(input);
for (const id of ['langSelect', 'drawerLangSelect']) {
  const select = document.createElement('select');
  select.setAttribute('id', id);
  for (const lang of i18n.SUPPORTED_LANGUAGES) {
    const option = document.createElement('option');
    option.value = lang.code;
    select.appendChild(option);
  }
  document.body.appendChild(select);
}
i18n.setLanguage('he');
assert.equal(document.documentElement.dir, 'rtl');
assert.equal(document.documentElement.lang, 'he');
assert.equal(localStorage.getItem('harmony_lang'), 'he');
assert.equal(i18n.getInitialLanguage(), 'he');
assert.equal(document.getElementById('drawerLangSelect').value, 'he');
assert.equal(input.getAttribute('placeholder'), 'שם (למשל HDMI 1)');
assert.equal(input.value, 'HDMI 1 / כניסה');
assert.equal(i18n.t('activities'), 'תרחישים');
assert.equal(i18n.tf('edit_activity_name', {name: '{id} $&'}), 'עריכת תרחיש: {id} $&');
assert.ok(!i18n.tfHtml('edit_activity_name', {name: '<script>x</script>'}).includes('<script>'));
for (const lang of i18n.SUPPORTED_LANGUAGES.filter(x => x.code !== 'he')) {
  i18n.setLanguage(lang.code);
  assert.equal(document.documentElement.dir, 'ltr');
  assert.equal(document.getElementById('drawerLangSelect').value, lang.code);
  assert.equal(input.value, 'HDMI 1 / כניסה');
}
i18n.setLanguage('invalid');
assert.equal(document.documentElement.dir, 'ltr');
assert.equal(i18n.getCurrentLanguage(), 'en');
const html = readFileSync(new URL('../android-app/index.html', import.meta.url), 'utf8');
for (const id of ['langSelect', 'drawerLangSelect']) {
  const select = html.match(new RegExp(`<select[^>]*id="${id}"[^>]*>([\\s\\S]*?)</select>`));
  assert.match(select[1], /value="he"/);
}
console.log('PASS: legacy Hebrew catalog, both selectors, RTL/LTR, persistence, placeholders, escaping and unsaved values');
