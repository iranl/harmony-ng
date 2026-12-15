/** `GET /api/icons` (docs/API.md 1.8): the stock files this Hub serves, then the uploaded ones. */
export const iconNamesFixture = ['tv.png', 'receiver.png', 'bulb_on.png', 'custom_kodi.png'];

/** `GET /api/custom-icons` (docs/API.md 1.8). */
export const customIconsFixture = {
  ok: true,
  icons: [
    {
      filename: 'custom_kodi.png',
      url: '/assets/icons/custom_kodi.png',
      size: 1240,
      type: 'custom',
      id: 'custom_kodi',
    },
    {
      filename: 'activity_12.png',
      url: '/assets/icons/activity_12.png',
      size: 980,
      type: 'activity',
      id: '12',
    },
  ],
};

/** `POST /api/custom-icons` (docs/API.md 1.8). */
export const uploadedIconFixture = {
  ok: true,
  filename: 'custom_living_lamp.png',
  url: '/assets/icons/custom_living_lamp.png',
  size: 1102,
};
