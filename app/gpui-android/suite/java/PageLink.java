package io.github.avias8.harmonyng.android;

import java.net.URI;
import java.net.URISyntaxException;
import java.util.Locale;

/** The app opens its own Hub's web UI or the project's public pages. No
 * arbitrary Android intent, userinfo, file URI, credentials or local API paths. */
final class PageLink {
    private PageLink() {}

    static boolean allowed(String value) {
        if (value == null || value.length() > 2048 || value.indexOf('\\') >= 0) return false;
        try {
            URI uri = new URI(value).parseServerAuthority();
            if (uri.getHost() == null || uri.getRawUserInfo() != null ||
                    uri.getRawAuthority().contains("%")) return false;
            String host = uri.getHost().toLowerCase(Locale.ROOT);
            boolean secure = "https".equals(uri.getScheme());
            if (!secure && !"http".equals(uri.getScheme())) return false;
            int port = uri.getPort();
            if (!uri.getRawAuthority().equalsIgnoreCase(host + (port < 0 ? "" : ":" + port))) return false;
            String path = uri.getRawPath();
            if (local(host)) {
                return (port == -1 || port == 8089) && (path.isEmpty() || path.equals("/")) &&
                    uri.getRawQuery() == null && uri.getRawFragment() == null;
            }
            if (!secure || (port != -1 && port != 443)) return false;
            if (host.equals("github.com")) {
                return path.matches("/(avias8|iranl)/harmony-ng(/[-a-zA-Z0-9_./+]+|/)?") &&
                    !path.contains("..") && !path.contains("//");
            }
            return host.equals("www.avivarma.ca") || host.equals("avias8.github.io");
        } catch (URISyntaxException | IllegalArgumentException rejected) {
            return false;
        }
    }

    private static boolean local(String host) {
        // parseServerAuthority has already checked the DNS or IPv6 syntax.
        if (host.endsWith(".local") || host.endsWith(".local.")) return true;
        if (host.startsWith("[")) return host.matches("\\[f[cd][a-f0-9]{2}:[a-f0-9:]+\\]");
        String[] parts = host.split("\\.", -1);
        if (parts.length != 4) return false;
        int[] octets = new int[4];
        for (int i = 0; i < 4; i++) {
            if (!parts[i].matches("0|[1-9][0-9]{0,2}")) return false;
            octets[i] = Integer.parseInt(parts[i]);
            if (octets[i] > 255) return false;
        }
        return octets[0] == 10 || octets[0] == 192 && octets[1] == 168 ||
            octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31 ||
            octets[0] == 169 && octets[1] == 254;
    }
}
