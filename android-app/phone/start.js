import { PhoneRemote } from './remote.js';

export async function start(app) {
  const back = document.createElement('button');
  back.className = 'btn btn-sm btn-primary';
  back.textContent = '‹ Remote';
  back.onclick = () => app.phoneRemote.ready();
  document.querySelector('.app-header .brand-icon').replaceWith(back);
  app.phoneRemote = new PhoneRemote(app);
  await app.init();
  await app.phoneRemote.ready();
}
