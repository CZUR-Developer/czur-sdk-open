import MarkdownIt from 'markdown-it';
import katex from 'katex';
import texmath from 'markdown-it-texmath';

const katexOptions = { throwOnError: false, trust: false, strict: 'warn' };
const markdown = new MarkdownIt({ html: false, linkify: false, breaks: true })
  .use(texmath, { engine: katex, delimiters: 'dollars', katexOptions })
  // Artifacts are displayed from authenticated local SDK assets, never loaded
  // automatically from arbitrary URLs embedded in recognition content.
  .disable('image');
markdown.validateLink = (url) => /^https?:\/\//i.test(url);
const defaultLinkOpen = markdown.renderer.rules.link_open || ((tokens, index, options, _env, renderer) => renderer.renderToken(tokens, index, options));
markdown.renderer.rules.link_open = (tokens, index, options, env, renderer) => {
  tokens[index].attrSet('target', '_blank');
  tokens[index].attrSet('rel', 'noopener noreferrer');
  return defaultLinkOpen(tokens, index, options, env, renderer);
};

export function renderOcrMarkdown(value) {
  return markdown.render(typeof value === 'string' ? value : '');
}

export function renderOcrFormula(value) {
  return katex.renderToString(typeof value === 'string' ? value : '', { ...katexOptions, displayMode: true });
}
