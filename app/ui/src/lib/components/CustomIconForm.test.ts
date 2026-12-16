import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { uploadedIconFixture } from '../../test/fixtures/icons';
import { decodeImage, resizeIcon, suggestsInvert } from '../icons/custom-icon';
import { HubError, type HubHttpClient } from '../services/http';
import CustomIconForm from './CustomIconForm.svelte';

// jsdom neither decodes nor draws images: the drawing is custom-icon.test.ts's.
vi.mock('../icons/custom-icon', async (actual) => ({
  ...(await actual<typeof import('../icons/custom-icon')>()),
  decodeImage: vi.fn(),
  resizeIcon: vi.fn(),
  suggestsInvert: vi.fn(),
}));

const picture = (name: string) => ({ name }) as unknown as HTMLImageElement;

beforeEach(() => {
  vi.mocked(decodeImage).mockReset();
  vi.mocked(decodeImage).mockImplementation(async (blob) => picture((blob as File).name ?? 'url'));
  vi.mocked(suggestsInvert).mockReturnValue(false);
  vi.mocked(resizeIcon).mockImplementation((image, invert) => ({
    dataUrl: `data:image/png;base64,${(image as unknown as { name: string }).name}`,
    base64: `${(image as unknown as { name: string }).name}${invert ? '-white' : ''}`,
    size: 64,
    bytes: 900,
  }));
});

function open(uploaded: readonly string[] = []) {
  const http = {
    getBlob: vi.fn(async () => new Blob()),
    post: vi.fn(async () => uploadedIconFixture),
  };
  const onuploaded = vi.fn();
  const { container } = render(CustomIconForm, {
    http: http as unknown as HubHttpClient,
    uploaded,
    onuploaded,
  });
  const choose = (file: File) =>
    userEvent.upload(container.querySelector<HTMLInputElement>('input[type="file"]')!, file);
  return { http, onuploaded, choose };
}

const png = (name: string) => new File(['png'], name, { type: 'image/png' });
const button = (name: string) => screen.getByRole('button', { name });
const nameField = () => screen.getByRole('textbox', { name: 'Icon name' });

describe('CustomIconForm', () => {
  it('fetches an address through the Hub only when asked, then uploads the resized icon', async () => {
    const { http, onuploaded } = open();
    expect(button('Fetch')).toBeDisabled();

    await userEvent.type(screen.getByRole('textbox', { name: 'Image address' }), 'ftp://x/a.png');
    expect(button('Fetch')).toBeDisabled();
    await userEvent.clear(screen.getByRole('textbox', { name: 'Image address' }));
    await userEvent.type(
      screen.getByRole('textbox', { name: 'Image address' }),
      'https://example.com/logos/Kodi%20Box.png?v=2',
    );
    expect(http.getBlob).not.toHaveBeenCalled();
    await userEvent.click(button('Fetch'));

    expect(http.getBlob).toHaveBeenCalledWith(
      expect.stringContaining('/api/custom-icons/proxy-fetch?url=https%3A%2F%2Fexample.com'),
      expect.anything(),
    );
    expect(await screen.findByRole('img', { name: 'Preview' })).toBeInTheDocument();
    expect(screen.getByText('64 × 64 px, 900 bytes')).toBeInTheDocument();
    expect(nameField()).toHaveValue('kodi_box');

    await userEvent.click(button('Upload and send to the remotes'));

    expect(http.post).toHaveBeenCalledWith('/api/custom-icons', {
      name: 'kodi_box',
      image_base64: 'url',
    });
    await waitFor(() => expect(onuploaded).toHaveBeenCalledWith('custom_living_lamp.png'));
    // The form is empty again.
    expect(screen.queryByRole('img', { name: 'Preview' })).toBeNull();
    expect(screen.getByRole('textbox', { name: 'Image address' })).toHaveValue('');
  });

  it('takes a file, offers the white silhouette for a dark one and uploads it white', async () => {
    vi.mocked(suggestsInvert).mockReturnValue(true);
    const { http, choose } = open();

    await choose(png('Lamp.png'));

    const invert = await screen.findByRole('switch', { name: /White silhouette/ });
    expect(invert).toBeChecked();
    await userEvent.type(nameField(), '{Control>}a{/Control}My Lamp!');
    await userEvent.click(button('Upload and send to the remotes'));

    expect(http.post).toHaveBeenCalledWith('/api/custom-icons', {
      name: 'my_lamp_',
      image_base64: 'Lamp.png-white',
    });
  });

  it('asks before replacing an uploaded icon of the same name', async () => {
    const { http, choose } = open(['custom_lamp.png']);
    await choose(png('lamp.png'));

    expect(await screen.findByText('An icon has this name: uploading replaces it.')).toBeVisible();
    await userEvent.click(button('Upload and send to the remotes'));
    expect(http.post).not.toHaveBeenCalled();

    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(http.post).not.toHaveBeenCalled();

    await userEvent.click(button('Upload and send to the remotes'));
    await userEvent.click(screen.getByRole('button', { name: 'Replace' }));
    expect(http.post).toHaveBeenCalledTimes(1);
  });

  it('shows only the image asked for last when an earlier one decodes late', async () => {
    let late: (image: HTMLImageElement) => void = () => {};
    vi.mocked(decodeImage)
      .mockImplementationOnce(() => new Promise((resolve) => (late = resolve)))
      .mockImplementationOnce(async () => picture('second.png'));
    const { choose } = open();

    await choose(png('first.png'));
    await choose(png('second.png'));
    await screen.findByText('64 × 64 px, 900 bytes');
    late(picture('first.png'));

    await waitFor(() => expect(nameField()).toHaveValue('second'));
    expect(screen.getByRole('img', { name: 'Preview' })).toHaveAttribute(
      'src',
      'data:image/png;base64,second.png',
    );
  });

  it('stays empty after an upload when an image asked for before it decodes late', async () => {
    let late: (image: HTMLImageElement) => void = () => {};
    const { http, choose } = open();
    await choose(png('first.png'));
    await screen.findByText('64 × 64 px, 900 bytes');
    vi.mocked(decodeImage).mockImplementationOnce(() => new Promise((resolve) => (late = resolve)));
    await choose(png('second.png'));

    await userEvent.click(button('Upload and send to the remotes'));
    await waitFor(() => expect(http.post).toHaveBeenCalledTimes(1));
    late(picture('second.png'));

    await new Promise((resolve) => setTimeout(resolve));
    expect(screen.queryByRole('img', { name: 'Preview' })).toBeNull();
    expect(screen.queryByRole('textbox', { name: 'Icon name' })).toBeNull();
  });

  it('says why when the file is no image or the Hub cannot fetch the address', async () => {
    vi.mocked(decodeImage).mockRejectedValueOnce(new DOMException('bad', 'EncodingError'));
    const { http, choose } = open();

    await choose(png('notes.txt'));
    expect(await screen.findByRole('alert')).toHaveTextContent(
      'This file is not an image the browser can read.',
    );

    http.getBlob.mockRejectedValueOnce(new HubError('http', 'Download failed', { status: 502 }));
    await userEvent.type(
      screen.getByRole('textbox', { name: 'Image address' }),
      'https://x.test/a.png',
    );
    await userEvent.click(button('Fetch'));
    expect(await screen.findByRole('alert')).toHaveTextContent(
      'The Hub could not fetch the image: Download failed',
    );
  });

  it('keeps the icon when the upload is refused, and refuses one still too large', async () => {
    const { http, choose, onuploaded } = open();
    http.post.mockRejectedValueOnce(
      new HubError('http', 'No room for more custom icons', { status: 507 }),
    );
    await choose(png('lamp.png'));
    await userEvent.click(await screen.findByRole('button', { name: /Upload/ }));

    expect(await screen.findByRole('alert')).toHaveTextContent(
      'The icon could not be uploaded: No room for more custom icons',
    );
    expect(screen.getByRole('img', { name: 'Preview' })).toBeInTheDocument();
    expect(onuploaded).not.toHaveBeenCalled();

    vi.mocked(resizeIcon).mockReturnValue({
      dataUrl: 'data:,',
      base64: '',
      size: 40,
      bytes: 17000,
    });
    await choose(png('photo.png'));
    expect(await screen.findByText(/still over 16 KB/)).toBeInTheDocument();
    expect(button('Upload and send to the remotes')).toBeDisabled();
  });
});
