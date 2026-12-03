import type {ReactNode} from 'react'
import {Children, isValidElement} from 'react'
import Link from '@docusaurus/Link'
import {translate} from '@docusaurus/Translate'
import useBrokenLinks from '@docusaurus/useBrokenLinks'
import {useAnchorTargetClassName} from '@docusaurus/theme-common'
import type {Props} from '@theme/Heading'

type PhrasingProps = {children?: ReactNode; href?: string; to?: unknown}

function containsLink(child: ReactNode): boolean {
  return isValidElement<PhrasingProps>(child) && (
    child.type === 'a' ||
    child.props.href !== undefined ||
    child.props.to !== undefined ||
    Children.toArray(child.props.children).some(containsLink)
  )
}

export default function Heading({as: As, id, className, children, ...props}: Props) {
  const brokenLinks = useBrokenLinks()
  const targetClass = useAnchorTargetClassName(id)

  // Keep the existing theme's title and anchor-less heading behavior.
  if (As === 'h1' || !id) return <As className={className} {...props}>{children}</As>

  brokenLinks.collectAnchor(id)
  const directLink = translate({
    id: 'theme.common.headingLinkTitle',
    message: 'Direct link to {heading}',
    description: 'Title for link to heading',
  }, {heading: typeof children === 'string' ? children : id})

  const parts = Children.toArray(children)

  // If a heading contains a link, use its adjacent text as the permalink so
  // the original links still work without nesting anchors.
  function permalink(content: ReactNode, alternate = false) {
    const classes = alternate
      ? 'docs-heading-link docs-heading-link--alternate'
      : 'docs-heading-link'
    return <Link className={classes} to={'#' + id} title={directLink}>{content}</Link>
  }

  let content = children
  let alternate: ReactNode
  if (!parts.some(containsLink)) {
    content = permalink(children)
  } else {
    const start = parts.findIndex(part =>
      !containsLink(part) && (typeof part !== 'string' || part.trim() !== ''),
    )
    if (start === -1) {
      alternate = permalink(directLink, true)
    } else {
      const nextLink = parts.findIndex((part, index) => index > start && containsLink(part))
      const end = nextLink === -1 ? parts.length : nextLink
      content = <>{parts.slice(0, start)}{permalink(parts.slice(start, end))}{parts.slice(end)}</>
    }
  }

  return (
    <>
      <As {...props} id={id} className={['anchor', targetClass, className].filter(Boolean).join(' ')}>
        {content}
      </As>
      {alternate}
    </>
  )
}
