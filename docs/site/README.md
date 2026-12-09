# Publishing the Hermes documentation

1. After the Documentation workflow lands on `main` in `Open-Pantheon/Hermes`, open
   **Settings → Pages → Build and deployment** and select **GitHub Actions** as
   the source. The workflow uses the project's standard Pages address
   [open-pantheon.github.io/Hermes](https://open-pantheon.github.io/Hermes/).
2. If the `github-pages` deployment environment uses a branch restriction,
   allow `main`. The workflow grants Pages write and OIDC permissions to the
   deployment job using the built-in token.
3. To publish immediately after setup, open **Actions → Documentation →
   Run workflow**, select `main`, and run it. Subsequent changes to the
   documentation or its build inputs on `main` trigger publication automatically.

The deployment job publishes the build from the same successful workflow run.
Open its **Deploy GitHub Pages artifact** step for the live URL. Pull requests
and forks still produce a downloadable `hermes-documentation` preview.
If the build fails, the existing site stays online.

Announcements continue to come from
[`feed.json` on the `feed` branch](https://raw.githubusercontent.com/Open-Pantheon/Hermes/feed/feed.json).
Publish notices through the existing [announcements process](../announcements.md).

[GitHub Pages setup documentation](https://docs.github.com/en/pages/getting-started-with-github-pages/configuring-a-publishing-source-for-your-github-pages-site)

## Product navigation

Hermes, Hestia, and Hermes-KMS have their own entry points and task-oriented
sidebars. All pages use the same Docusaurus docs collection and site search.
This keeps the documentation together for cross-product tasks such as pairing
or configuring virtual displays, while giving each product its own navigation.

Imported companion pages retain their pinned sources, document IDs, and
`/companions/` URLs. Each page belongs to its product sidebar. Use a
[Docusaurus sidebar reference](https://docusaurus.io/docs/sidebar/multiple-sidebars#the-ref-item)
when linking to one of those pages from another sidebar. A reference links
to the page without assigning its sidebar or pagination.
