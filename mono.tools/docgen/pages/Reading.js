/* Static reading aids; Doxygen retains ownership of search and clipboard behavior. */
(function () {
    "use strict";

    function unusedId(base) {
        let candidate = base;
        let suffix = 2;
        while (document.getElementById(candidate)) {
            candidate = base + "-" + suffix++;
        }
        return candidate;
    }

    function headingLabel(heading) {
        const copy = heading.cloneNode(true);
        copy.querySelectorAll("a.anchorlink").forEach(function (anchor) {
            anchor.remove();
        });
        return copy.textContent.replace(/\s+/g, " ").trim();
    }

    function isEditor(target) {
        return target instanceof Element && (target.isContentEditable ||
            target.closest("input, textarea, select, [contenteditable]:not([contenteditable='false']), [role='textbox'], .CodeMirror, .monaco-editor"));
    }

    function enableCopyButtons() {
        document.querySelectorAll("doxygen-awesome-fragment-copy-button").forEach(function (button) {
            if (button.dataset.readingAccessible) {
                return;
            }
            button.dataset.readingAccessible = "true";
            button.tabIndex = 0;
            button.setAttribute("role", "button");
            button.setAttribute("aria-label", "Copy code");
            button.querySelectorAll("svg").forEach(function (icon) {
                icon.setAttribute("aria-hidden", "true");
                icon.setAttribute("focusable", "false");
            });
            button.addEventListener("keydown", function (event) {
                if (event.key === "Enter" || event.key === " ") {
                    event.preventDefault();
                    if (!event.repeat) {
                        button.click();
                    }
                }
            });
        });
    }

    function pageUrl(link) {
        const href = link.getAttribute("href");
        if (!href || href.startsWith("#")) {
            return null;
        }
        const url = new URL(href, document.baseURI);
        return /^(https?|file):$/.test(url.protocol) ? url : null;
    }

    function isCurrentPage(url) {
        return url && url.origin === window.location.origin &&
            url.pathname.replace(/\/index\.html$/, "/") === window.location.pathname.replace(/\/index\.html$/, "/");
    }

    function addPageContext(content) {
        const title = content.querySelector(".header .title");
        if (!title) {
            return;
        }
        if (!/^H[1-6]$/.test(title.tagName)) {
            title.setAttribute("role", "heading");
            title.setAttribute("aria-level", "1");
        }
        if (!title.id) {
            title.id = unusedId("reading-page-title");
        }
        const main = content.matches("main, [role='main']") ? content : document.querySelector("main, [role='main']");
        if (main && !main.hasAttribute("aria-label") && !main.hasAttribute("aria-labelledby")) {
            main.setAttribute("aria-labelledby", title.id);
        }
        const navigation = document.createElement("nav");
        navigation.className = "reading-breadcrumbs";
        navigation.setAttribute("aria-label", "Breadcrumb");
        const list = document.createElement("ol");
        const home = new URL("index.html", document.baseURI);
        const seen = new Set([home.href]);
        function appendLink(label, href) {
            const item = document.createElement("li");
            const link = document.createElement("a");
            link.textContent = label;
            link.href = href;
            item.appendChild(link);
            list.appendChild(item);
        }
        appendLink("Overview", home.href);
        document.querySelectorAll("#nav-path li.navelem a").forEach(function (link) {
            const url = pageUrl(link);
            if (!url || isCurrentPage(url) || seen.has(url.href)) {
                return;
            }
            seen.add(url.href);
            appendLink(link.textContent.trim(), url.href);
        });
        const current = document.createElement("li");
        current.textContent = headingLabel(title);
        current.setAttribute("aria-current", "page");
        list.appendChild(current);
        navigation.appendChild(list);
        const header = title.closest(".header");
        header.insertBefore(navigation, header.firstChild);
    }

    function trackNavigation() {
        const tree = document.getElementById("nav-tree-contents");
        if (!tree) {
            return;
        }
        tree.setAttribute("role", "navigation");
        tree.setAttribute("aria-label", "Documentation");
        let queued = false;
        function update() {
            queued = false;
            tree.querySelectorAll(".item > a").forEach(function (toggle) {
                const arrow = toggle.querySelector(".arrow");
                const label = toggle.parentElement.querySelector(".label");
                if (!arrow || !label) {
                    return;
                }
                // Doxygen changes the arrow when its own expansion state changes, including lazy loads.
                const expanded = arrow.textContent.trim() === "\u25bc";
                toggle.setAttribute("role", "button");
                toggle.setAttribute("aria-expanded", String(expanded));
                toggle.setAttribute("aria-label", (expanded ? "Collapse " : "Expand ") + label.textContent.trim());
                arrow.setAttribute("aria-hidden", "true");
                if (!toggle.dataset.readingAccessible) {
                    toggle.dataset.readingAccessible = "true";
                    toggle.addEventListener("keydown", function (event) {
                        // Enter already activates the native anchor.
                        if (event.key === " ") {
                            event.preventDefault();
                            if (!event.repeat) {
                                toggle.click();
                            }
                        }
                    });
                }
            });
            const sync = document.getElementById("nav-sync");
            if (sync) {
                sync.setAttribute("role", "button");
                sync.tabIndex = 0;
                sync.setAttribute("aria-label", "Keep sidebar on the current page");
                sync.setAttribute("aria-pressed", String(sync.classList.contains("sync")));
                if (!sync.dataset.readingAccessible) {
                    sync.dataset.readingAccessible = "true";
                    sync.addEventListener("keydown", function (event) {
                        if (event.key === "Enter" || event.key === " ") {
                            event.preventDefault();
                            if (!event.repeat) {
                                sync.click();
                            }
                        }
                    });
                }
            }
            tree.querySelectorAll(".label > a").forEach(function (link) {
                const url = pageUrl(link);
                const selected = link.closest(".item.selected") && isCurrentPage(url) && !url.hash;
                if (selected && link.getAttribute("aria-current") !== "page") {
                    link.setAttribute("aria-current", "page");
                } else if (!selected && link.hasAttribute("aria-current")) {
                    link.removeAttribute("aria-current");
                }
            });
        }
        function schedule() {
            if (!queued) {
                queued = true;
                queueMicrotask(update);
            }
        }
        new MutationObserver(schedule).observe(document.getElementById("nav-tree") || tree, {
            childList: true, subtree: true, attributes: true, attributeFilter: ["class", "id"]
        });
        window.addEventListener("hashchange", schedule);
        update();
    }

    function enableMobileNavigation() {
        const toggle = document.getElementById("main-menu-state");
        const label = document.querySelector("label.main-menu-btn");
        if (!toggle || !label || toggle.dataset.readingAccessible) {
            return;
        }
        toggle.dataset.readingAccessible = "true";
        toggle.setAttribute("aria-label", "Navigation menu");
        toggle.setAttribute("aria-controls", "main-menu");
        // Some Doxygen versions write the label text on both sides of the icon;
        // keep the first and blank the rest.
        let labelled = false;
        label.childNodes.forEach(function (node) {
            if (node.nodeType === Node.TEXT_NODE && node.textContent.trim().length > 0) {
                node.textContent = labelled ? "" : " Menu";
                labelled = true;
            }
        });
    }

    function trackHeaderControls() {
        const top = document.getElementById("top");
        if (!top) {
            return;
        }
        function update() {
            enableMobileNavigation();
            top.querySelectorAll("#MSearchField, #MSearchSelect, #MSearchClose").forEach(function (control) {
                if (control.dataset.readingAccessible) {
                    return;
                }
                control.dataset.readingAccessible = "true";
                if (control.id === "MSearchField") {
                    control.setAttribute("aria-label", "Search documentation");
                    control.setAttribute("aria-keyshortcuts", "/");
                    control.title = "Search documentation (/)";
                    return;
                }
                control.setAttribute("role", "button");
                control.tabIndex = 0;
                control.setAttribute("aria-label", control.id === "MSearchSelect" ?
                    "Filter search results" : "Clear search");
            });
        }
        // Doxygen replaces the search controls on resize, and can create the menu after load.
        new MutationObserver(update).observe(top, { childList: true, subtree: true });
        update();
        top.addEventListener("click", function (event) {
            if (!(event.target instanceof Element) || !event.target.closest("#MSearchSelect")) {
                return;
            }
            const search = window.searchBox;
            if (search) {
                // Hover can already have opened the native filter before a pointer click arrives.
                search.OnSearchSelectShow();
                search.DOMSearchSelectWindow().focus();
            }
        });
        document.addEventListener("keydown", function (event) {
            if (event.defaultPrevented || event.isComposing || event.ctrlKey || event.altKey || event.metaKey) {
                return;
            }
            const control = event.target;
            if (control instanceof Element && control.id === "MSearchSelect" &&
                (event.key === "Enter" || event.key === " " || event.key === "ArrowDown")) {
                const search = window.searchBox;
                if (!search) {
                    return;
                }
                event.preventDefault();
                if (event.repeat) {
                    return;
                }
                // The initial control handles Enter and Down itself; replacement controls lose that listener.
                const popup = search.DOMSearchSelectWindow();
                if (popup.style.display === "block") {
                    search.CloseSelectionWindow();
                } else {
                    search.OnSearchSelectShow();
                    popup.focus();
                }
            } else if (control instanceof Element && control.id === "MSearchClose" && event.key === " ") {
                // Enter already follows Doxygen's native clear-search anchor.
                event.preventDefault();
                if (!event.repeat) {
                    control.click();
                }
            } else if (event.key === "Escape" && window.matchMedia("(max-width: 767px)").matches) {
                const toggle = document.getElementById("main-menu-state");
                if (toggle && toggle.checked) {
                    event.preventDefault();
                    toggle.click();
                    toggle.focus({ preventScroll: true });
                }
            }
        });
    }

    function initialise() {
        const content = document.getElementById("doc-content");
        if (!content || content.dataset.readingReady) {
            return;
        }
        content.dataset.readingReady = "true";
        if (!content.hasAttribute("tabindex")) {
            content.tabIndex = -1;
        }
        if (!document.querySelector("main, [role='main']")) {
            content.setAttribute("role", "main");
        }
        addPageContext(content);
        trackNavigation();
        trackHeaderControls();
        const skip = document.createElement("a");
        skip.className = "reading-skip-link";
        skip.href = "#doc-content";
        skip.textContent = "Skip to content";
        skip.addEventListener("click", function () { content.focus({ preventScroll: true }); });
        document.body.insertBefore(skip, document.body.firstChild);
        document.addEventListener("keydown", function (event) {
            if (event.key !== "/" || event.defaultPrevented || event.ctrlKey || event.altKey ||
                event.metaKey || event.isComposing || isEditor(event.target)) {
                return;
            }
            const search = Array.from(document.querySelectorAll("[id='MSearchField']")).find(function (candidate) {
                return !candidate.disabled && !candidate.readOnly && !candidate.closest("[hidden], [inert]") &&
                    candidate.getClientRects().length > 0 && window.getComputedStyle(candidate).visibility === "visible";
            });
            if (!search) {
                return;
            }
            event.preventDefault();
            search.focus();
        });
        enableCopyButtons();
    }

    // The vendor installs its copy controls in an earlier DOMContentLoaded listener.
    if (document.readyState === "loading" || document.readyState === "interactive") {
        document.addEventListener("DOMContentLoaded", initialise, { once: true });
    } else {
        initialise();
    }
    // Also handles scripts inserted after DOMContentLoaded, without polling the document.
    window.addEventListener("load", function () {
        initialise();
        enableCopyButtons();
    }, { once: true });
}());
