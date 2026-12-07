/** A crash frame in words: an unnamed one ("??", e.g. ROM code or a smashed
 *  stack) keeps its address, so the row still says where it died (#214). */
export const frameLabel = (f: { fn: string; addr?: string }): string =>
  f.fn === "??" && f.addr ? `?? ${f.addr}` : f.fn;
