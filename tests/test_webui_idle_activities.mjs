// Exercise the same remote view as the web app, with no network or Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const { HarmonyAppActivitiesView } = await import('../android-app/src/app/app_activities_view.js');
const { t, tf } = await import('../android-app/src/i18n.js');
const test = makeChecker('Idle activity remote');
const container = document.createElement('div');
container.setAttribute('id', 'activityRemoteContainer');
body.appendChild(container);
const off = { id: '-1', name: 'PowerOff' };
const tv = { id: 7, name: 'TV & <Games>', type: 'television' };
const radio = { id: 'radio', label: 'Radio' };
const starts = [];
const app = Object.create(HarmonyAppActivitiesView.prototype);
app.activeHub = { host: 'localhost' };
app.isHubOnline = true;
app.inventory = { devices: [] };
app.activitiesData = { currentId: '-1', activities: [off, tv, radio] };
app.activitiesRead = true;
app.startActivity = id => starts.push(id);

await test.check('keeps Hub order, labels and string IDs when starting activities', async () => {
  await app.renderActivityRemote();
  const card = container.firstChild;
  assert.ok(card._classes().has('card') && card._classes().has('idle-activities'), `card class: ${card.className}`);
  assert.equal(card.querySelector('h3').textContent, t('status_standby'));
  assert.equal(container.querySelectorAll('.idle-activity-grid').length, 1);
  const buttons = container.querySelectorAll('.btn-start-act-idle');
  for (const b of buttons) {
    assert.equal(b.children.length, 2, 'icon and label');
    assert.equal(b.children[0].getAttribute('aria-hidden'), 'true');
    assert.ok(b.children[0].innerHTML.trim(), 'the icon has markup');
  }
  assert.deepEqual(buttons.map(b => b.textContent), [tv.name, radio.label]);
  assert.equal(buttons[0].getAttribute('aria-label'), tf('start_activity_name', { name: tv.name }));
  assert.equal(buttons[0].type, 'button');
  assert.deepEqual(starts, []);
  await buttons[1].click();
  await buttons[0].click();
  assert.deepEqual(starts, ['radio', '7']);
});

await test.check('a refresh with only PowerOff clears the old choices', async () => {
  app.activitiesData.activities = [off, { id: 'other', label: 'Power Off' }];
  await app.renderActivityRemote();
  assert.equal(container.querySelectorAll('button').length, 0);
  assert.ok(container.textContent.includes(t('no_activities_found')));
});

await test.check('an unread list does not say there are no activities', async () => {
  app.activitiesData = { activities: [], currentId: '-1', currentName: t('sign_in_required'), isOffline: false };
  app.activitiesRead = false;
  await app.renderActivityRemote();
  assert.equal(container.querySelector('h3').textContent, t('status_standby'));
  assert.ok(!container.textContent.includes(t('no_activities_found')), container.textContent);
  assert.equal(container.querySelectorAll('button').length, 0);
  app.activitiesRead = true;
});

await test.check('a running activity still opens its remote', async () => {
  app.activitiesData = { currentId: '7', activities: [tv] };
  let rendered;
  app.remoteEngine = { render: (root, options) => { rendered = options.target; } };
  await app.renderActivityRemote();
  assert.equal(rendered, tv);
});

test.finish();
