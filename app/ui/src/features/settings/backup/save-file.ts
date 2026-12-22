/** Hands a text file to the browser's download, under `name`. */
export function saveFile(name: string, text: string): void {
  const url = URL.createObjectURL(new Blob([text], { type: 'application/octet-stream' }));
  const link = document.createElement('a');
  link.href = url;
  link.download = name;
  link.click();
  // Some browsers read the file after the click returns: the URL goes a second later.
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
