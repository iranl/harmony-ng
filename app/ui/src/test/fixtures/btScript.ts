/**
 * A Bluetooth custom code that is a script (docs/API.md 3.5, `BT:SCRIPT:` and its steps), and
 * the frames that try it from the app, a step at a time (10.7a `bt_text` and 10.7 `bt_key`, here
 * without their `msgId`, and without the `target` a device with a host address adds).
 */
export const btScriptCodeFixture = 'BT:SCRIPT:TEXT news';

export const btScriptFramesFixture = [{ action: 'bt_text', text: 'news' }];
