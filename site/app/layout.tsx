import type { Metadata, Viewport } from "next";
import { Instrument_Sans, JetBrains_Mono } from "next/font/google";
import { Header } from "@/components/Header";
import { Footer } from "@/components/Footer";
import { Clipboard } from "@/components/Clipboard";
import { site } from "@/site.config.ts";
import "./globals.css";

const sans = Instrument_Sans({ subsets: ["latin"], variable: "--font-sans", display: "swap" });
const mono = JetBrains_Mono({ subsets: ["latin"], variable: "--font-mono", display: "swap" });

export const metadata: Metadata = {
  metadataBase: new URL(site.url),
  title: { default: site.name, template: `%s · ${site.name}` },
  description: site.description,
  // icon.svg is black or white to match the system theme. /favicon.ico is only the unlinked fallback for old clients.
  icons: { icon: { url: "/icon.svg", type: "image/svg+xml" }, apple: "/apple-touch-icon.png" },
};

// The site is dark unless the visitor picks light, whatever the system setting is. Header updates this with the theme.
export const viewport: Viewport = { themeColor: "#0a0a0b" };

// Dark by default; a saved choice wins. Runs before paint, so there is no flash.
const theme = `try{var t=localStorage.getItem("theme");if(t==="light")document.documentElement.dataset.theme="light"}catch(e){}`;

export default function RootLayout({ children }: { children: React.ReactNode }) {
  return (
    <html lang="en" data-theme="dark" className={`${sans.variable} ${mono.variable}`} suppressHydrationWarning>
      <head>
        <link rel="describedby" type="text/markdown" href="/llms.txt" />
        <script dangerouslySetInnerHTML={{ __html: theme }} />
      </head>
      <body>
        <Header />
        <main id="main">{children}</main>
        <Footer />
        <Clipboard />
      </body>
    </html>
  );
}
