import type {Config} from '@docusaurus/types';
import type {Options, ThemeConfig} from '@docusaurus/preset-classic';
import {themes as prismThemes} from 'prism-react-renderer';
import {parseFrontMatter, resolveDocSourceLink} from './content-routing';
import {companionPath, localDocs, remoteSources} from './content-sources.mjs';

const repository = 'https://github.com/Open-Pantheon/Hermes';
const publishedUrl = process.env.HERMES_DOCS_URL;
const companionDocs = remoteSources.flatMap(source => source.paths.map(path => companionPath(source, path)));

export default {
  title: 'Hermes and Hestia documentation',
  tagline: 'The self-hosted game streaming stack for Linux',
  url: publishedUrl ?? 'http://localhost:3000',
  baseUrl: process.env.HERMES_DOCS_BASE_URL ?? '/',
  noIndex: !publishedUrl,

  favicon: 'hermes.ico',
  staticDirectories: ['.generated', 'static', '../../src_assets/common/branding'],
  onBrokenLinks: 'throw',
  onBrokenAnchors: 'throw',
  onDuplicateRoutes: 'throw',
  markdown: {
    format: 'detect',
    parseFrontMatter,
    hooks: {onBrokenMarkdownLinks: 'throw'},
  },

  presets: [
    ['classic', {
      docs: {
        path: '../..',
        routeBasePath: '/',
        sidebarPath: './sidebars.ts',
        include: [...localDocs, ...companionDocs],
        exclude: ['**/_*.{md,mdx}', '**/_*/**', '**/*.test.{md,mdx}', '**/__tests__/**', 'docs/codex/**', 'docs/feed/**', 'docs/site/**'],
        beforeDefaultRemarkPlugins: [resolveDocSourceLink],
        editUrl: ({docPath}) => docPath.startsWith('docs/') ? repository + '/edit/main/' + docPath : undefined,
      },
      blog: false,
      theme: {customCss: './src/css/custom.css'},
      sitemap: publishedUrl ? {} : false,
    } satisfies Options],
  ],

  themes: [
    ['@easyops-cn/docusaurus-search-local', {
      indexBlog: false,
      forceIgnoreNoIndex: !publishedUrl,
      docsRouteBasePath: '/',
    }],
  ],

  themeConfig: {
    colorMode: {respectPrefersColorScheme: true},
    docs: {
      sidebar: {autoCollapseCategories: true},
    },
    navbar: {
      title: 'Hermes',
      logo: {alt: '', src: 'hermes.svg', width: 28, height: 28},
      items: [
        {type: 'docSidebar', sidebarId: 'guides', label: 'Hermes', position: 'left'},
        {type: 'docSidebar', sidebarId: 'hestia', label: 'Hestia', position: 'left'},
        {type: 'docSidebar', sidebarId: 'hermesKms', label: 'Hermes-KMS', position: 'left'},
        {type: 'docSidebar', sidebarId: 'developers', label: 'Developers', position: 'left'},
        {type: 'docSidebar', sidebarId: 'project', label: 'Project', position: 'left'},
        {href: repository + '/releases', label: 'Releases', className: 'docs-action-link docs-action-link--releases', position: 'right'},
        {href: repository, label: 'GitHub', className: 'docs-action-link docs-action-link--github', position: 'right'},
      ],
    },
    footer: {
      links: [
        {
          title: 'The stack',
          items: [
            {label: 'Hermes', to: '/getting_started'},
            {label: 'Hestia', to: '/hestia'},
            {label: 'Hermes-KMS', to: '/hermes-kms'},
          ],
        },
        {
          title: 'Guides',
          items: [
            {label: 'Getting started', to: '/getting_started'},
            {label: 'Configuration', to: '/configuration'},
            {label: 'Troubleshooting', to: '/troubleshooting'},
          ],
        },
        {
          title: 'Developers',
          items: [
            {label: 'Build from source', to: '/building'},
            {label: 'HTTP API', to: '/api'},
            {label: 'C++ reference', href: 'pathname:///reference/cpp/index.htm'},
          ],
        },
        {
          title: 'Project',
          items: [
            {label: 'Roadmap', to: '/product-roadmap'},
            {label: 'Releases', className: 'docs-action-link docs-action-link--releases', href: repository + '/releases'},
            {label: 'GitHub', className: 'docs-action-link docs-action-link--github', href: repository},
          ],
        },
      ],
    },
    prism: {
      theme: prismThemes.github,
      darkTheme: prismThemes.dracula,
      additionalLanguages: ['bash', 'cpp', 'ini', 'json', 'toml', 'yaml'],
    },
  } satisfies ThemeConfig,
} satisfies Config;
