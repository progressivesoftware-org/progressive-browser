// SPDX-License-Identifier: AGPL-3.0-only
// pb_page_inject.h: Clean-room AGPL-3.0-only runtime anti-fingerprinting
// hardening (seeded per-session & rotated on New Identity) and distraction-free
// Reader Mode DOM transformer, shared across CEF and direct //content/.
#ifndef PB_PAGE_INJECT_H
#define PB_PAGE_INJECT_H

#include "pb_engine_capi.h"

#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// Builds an idempotent JS IIFE enforcing Progressive Browser's runtime
// anti-fingerprinting & PrivacyTests.org API defenses keyed by
// pol->fingerprint_seed (which rotates on every New Identity / Ctrl+Shift+U).
// Returns length written, or 0 on overflow.
static inline size_t pb_build_privacy_inject_js(const pb_engine_policy *pol,
                                                char *out, size_t out_cap) {
  if (!pol || !out || out_cap < 512)
    return 0;
  uint64_t seed = pol->fingerprint_seed;
  if (seed == 0)
    seed = 0x50425F5345454431ULL;
  uint32_t s_lo = (uint32_t)(seed & 0xFFFFFFFFu);
  uint32_t s_hi = (uint32_t)((seed >> 32) & 0xFFFFFFFFu);

  int n1 = snprintf(
      out, out_cap,
      "(function(){"
      "'use strict';"
      "if(window.__pbPrivSeed===%u)return;"
      "window.__pbPrivSeed=%u;"
      "var S=(%u^%u)>>>0;"
      "try{var o=String(location.origin||'');for(var i=0;i<o.length;i++)S=(Math.imul(S^o.charCodeAt(i),16777619))>>>0;}catch(_){}"
      "function prng(k){var x=(S^((k|0)*2654435761))>>>0;x^=x>>>16;x=Math.imul(x,2246822507)>>>0;x^=x>>>13;x=Math.imul(x,3266489909)>>>0;return((x^(x>>>16))>>>0)/4294967296;}"
      "function def(obj,prop,val){try{Object.defineProperty(obj,prop,{get:function(){return val;},configurable:true});}catch(_){}}"
      "var rfp=%d,cn=%d,wgl=%d,aud=%d,hw=%d,tz=%d,gpc=%d,dnt=%d,"
      "pings=%d,clip=%d,saa=%d,eme=%d,cks=%d,sync=%d,pl=%d,fs=%d,"
      "pip=%d,onl=%d,bu=%d,paste=%d,ctx=%d;"
      "if(gpc)def(Navigator.prototype,'globalPrivacyControl',true);"
      "if(dnt)def(Navigator.prototype,'doNotTrack','1');"
      "if(pings&&Navigator.prototype.sendBeacon){Navigator.prototype.sendBeacon=function(){return false;};}"
      "if(hw||rfp){"
      "  def(Navigator.prototype,'hardwareConcurrency',4);"
      "  def(Navigator.prototype,'deviceMemory',4);"
      "  try{var emptyArr=[];def(Navigator.prototype,'plugins',emptyArr);def(Navigator.prototype,'mimeTypes',emptyArr);}catch(_){}"
      "  if(Navigator.prototype.getBattery)Navigator.prototype.getBattery=function(){return Promise.reject(new DOMException('Blocked','NotAllowedError'));};"
      "  if(Navigator.prototype.getGamepads)Navigator.prototype.getGamepads=function(){return[];};"
      "  ['usb','bluetooth','hid','serial','gpu','keyboard','credentials','managed'].forEach(function(k){if(k in Navigator.prototype)def(Navigator.prototype,k,undefined);});"
      "}"
      "if(rfp){"
      "  try{var pn=Performance.prototype.now;Performance.prototype.now=function(){return Math.floor(pn.call(this));};}catch(_){}"
      "  try{var gb=Element.prototype.getBoundingClientRect;var eps=(prng(7)-0.5)*0.002;"
      "    Element.prototype.getBoundingClientRect=function(){var r=gb.call(this);"
      "      return new DOMRect(r.x+eps,r.y+eps,r.width,r.height);};}catch(_){}"
      "}",
      s_lo, s_lo, s_lo, s_hi,
      pol->fp_resist_fingerprinting ? 1 : 0, pol->fp_canvas_noise ? 1 : 0,
      pol->fp_webgl_mask ? 1 : 0, pol->fp_audio_noise ? 1 : 0,
      pol->fp_cap_hardware ? 1 : 0, pol->fp_spoof_timezone_utc ? 1 : 0,
      pol->send_gpc ? 1 : 0, pol->send_dnt ? 1 : 0,
      pol->block_hyperlink_auditing ? 1 : 0, pol->block_clipboard_read ? 1 : 0,
      pol->block_storage_access_api ? 1 : 0, pol->disable_eme ? 1 : 0,
      pol->disable_cookie_store ? 1 : 0, pol->disable_cross_tab_sync ? 1 : 0,
      pol->disable_pointer_lock ? 1 : 0, pol->disable_fullscreen_api ? 1 : 0,
      pol->disable_video_pip ? 1 : 0, pol->spoof_navigator_online ? 1 : 0,
      pol->block_back_hijack_beforeunload ? 1 : 0,
      pol->force_allow_paste ? 1 : 0, pol->force_context_menu ? 1 : 0);
  if (n1 < 0 || (size_t)n1 >= out_cap)
    return 0;

  static const char kPart2[] =
      "if(cn&&rfp){"
      "  try{var gi=CanvasRenderingContext2D.prototype.getImageData;"
      "    CanvasRenderingContext2D.prototype.getImageData=function(x,y,w,h){"
      "      var d=gi.call(this,x,y,w,h);var b=d.data;var step=Math.max(4,((b.length/256)|0)*4);"
      "      for(var i=0;i<b.length;i+=step){var j=prng(i)<0.5?-1:1;b[i]=Math.min(255,Math.max(0,b[i]+j));}"
      "      return d;};}catch(_){}"
      "  try{var td=HTMLCanvasElement.prototype.toDataURL;"
      "    HTMLCanvasElement.prototype.toDataURL=function(){"
      "      try{var c=this.getContext('2d');if(c&&this.width>0&&this.height>0){"
      "        var p=c.getImageData(0,0,1,1);p.data[0]=(p.data[0]^(prng(11)<0.5?1:0))&255;c.putImageData(p,0,0);}}catch(_){}"
      "      return td.apply(this,arguments);};}catch(_){}"
      "}"
      "if(wgl&&rfp){"
      "  function patchGl(P){if(!P||!P.getParameter)return;var gp=P.getParameter;"
      "    P.getParameter=function(p){if(p===37445)return'Mesa';if(p===37446)return'Mesa OpenGL';return gp.call(this,p);};}"
      "  patchGl(window.WebGLRenderingContext&&WebGLRenderingContext.prototype);"
      "  patchGl(window.WebGL2RenderingContext&&WebGL2RenderingContext.prototype);"
      "}"
      "if(aud&&rfp){"
      "  try{var gc=AudioBuffer.prototype.getChannelData;"
      "    AudioBuffer.prototype.getChannelData=function(ch){var arr=gc.call(this,ch);"
      "      for(var i=0;i<arr.length;i+=257){arr[i]+=(prng(i+ch*13)-0.5)*1e-6;}return arr;};}catch(_){}"
      "}"
      "if(tz){"
      "  Date.prototype.getTimezoneOffset=function(){return 0;};"
      "  try{var ro=Intl.DateTimeFormat.prototype.resolvedOptions;"
      "    Intl.DateTimeFormat.prototype.resolvedOptions=function(){var r=ro.call(this);r.timeZone='UTC';return r;};}catch(_){}"
      "}"
      "if(clip&&navigator.clipboard){"
      "  var rej=function(){return Promise.reject(new DOMException('Clipboard read blocked','NotAllowedError'));};"
      "  try{navigator.clipboard.read=rej;navigator.clipboard.readText=rej;}catch(_){}"
      "}"
      "if(saa&&Document.prototype.requestStorageAccess){Document.prototype.requestStorageAccess=function(){return Promise.reject(new DOMException('Blocked','NotAllowedError'));};}"
      "if(eme&&Navigator.prototype.requestMediaKeySystemAccess){Navigator.prototype.requestMediaKeySystemAccess=function(){return Promise.reject(new DOMException('EME/DRM disabled','NotSupportedError'));};}"
      "if(cks&&'cookieStore' in window){def(window,'cookieStore',undefined);}"
      "if(sync){if('BroadcastChannel' in window)def(window,'BroadcastChannel',undefined);if(Navigator.prototype.locks)def(Navigator.prototype,'locks',undefined);}"
      "if(pl&&Element.prototype.requestPointerLock){Element.prototype.requestPointerLock=function(){return Promise.reject(new DOMException('Blocked','SecurityError'));};}"
      "if(fs&&Element.prototype.requestFullscreen){Element.prototype.requestFullscreen=function(){return Promise.reject(new DOMException('Blocked','TypeError'));};}"
      "if(pip){def(Document.prototype,'pictureInPictureEnabled',false);}"
      "if(onl){def(Navigator.prototype,'onLine',true);}"
      "if(bu){window.addEventListener('beforeunload',function(e){e.stopImmediatePropagation();},true);}"
      "if(paste){window.addEventListener('paste',function(e){e.stopImmediatePropagation();},true);}"
      "if(ctx){window.addEventListener('contextmenu',function(e){e.stopImmediatePropagation();},true);}"
      "})();\n";

  size_t p2len = sizeof(kPart2) - 1u;
  if ((size_t)n1 + p2len >= out_cap)
    return 0;
  memcpy(out + (size_t)n1, kPart2, p2len + 1u);
  return (size_t)n1 + p2len;
}

// Builds a clean-room distraction-free Reader Mode DOM transformer IIFE.
// Extracts the main article/body text, strips clutter/nav/ads/scripts, and
// applies high-contrast WCAG AAA reading typography.
static inline size_t pb_build_reader_mode_js(int dark_theme, char *out,
                                             size_t out_cap) {
  if (!out || out_cap < 512)
    return 0;
  const char *bg = dark_theme ? "#18181f" : "#faf9f5";
  const char *fg = dark_theme ? "#ececf4" : "#1a1a22";
  const char *muted = dark_theme ? "#a8a8be" : "#525264";
  const char *link = dark_theme ? "#80c4ff" : "#0050b3";
  const char *codebg = dark_theme ? "#242430" : "#efede6";
  int n = snprintf(
      out, out_cap,
      "(function(){"
      "'use strict';"
      "if(document.getElementById('__pb_reader_root'))return;"
      "var title=document.title||location.hostname;"
      "var src=document.querySelector('article,main,[role=\"main\"],.post-content,.article-body,#content')||document.body;"
      "if(!src)return;"
      "var clone=src.cloneNode(true);"
      "clone.querySelectorAll('script,style,noscript,iframe,nav,aside,footer,header,form,[role=\"banner\"],[role=\"navigation\"],[class*=\"cookie\"],[class*=\"ad-\"],[id*=\"ad-\"]').forEach(function(n){n.remove();});"
      "document.documentElement.innerHTML='';"
      "var head=document.createElement('head');"
      "var meta=document.createElement('meta');meta.setAttribute('charset','utf-8');head.appendChild(meta);"
      "var st=document.createElement('style');"
      "st.textContent='html,body{margin:0;padding:0;background:%s;color:%s;font:19px/1.72 Georgia,DejaVu Serif,serif;}"
      "#__pb_reader_root{max-width:68ch;margin:40px auto 72px;padding:0 24px;}"
      "#__pb_reader_hdr{border-bottom:1px solid %s;padding-bottom:14px;margin-bottom:26px;}"
      "#__pb_reader_hdr h1{font:700 30px/1.25 system-ui,DejaVu Sans,sans-serif;margin:0 0 8px;}"
      "#__pb_reader_hdr small{color:%s;font:13px/1.4 system-ui,sans-serif;}"
      "a{color:%s;}img,svg,video{max-width:100%%;height:auto;border-radius:6px;}"
      "pre,code{background:%s;padding:2px 5px;border-radius:4px;font-family:DejaVu Sans Mono,monospace;font-size:0.88em;overflow-x:auto;}"
      "pre{padding:12px 16px;}blockquote{border-left:3px solid %s;margin:18px 0;padding:4px 16px;color:%s;}';"
      "head.appendChild(st);"
      "var body=document.createElement('body');"
      "var root=document.createElement('div');root.id='__pb_reader_root';"
      "var hdr=document.createElement('div');hdr.id='__pb_reader_hdr';"
      "var h1=document.createElement('h1');h1.textContent=title;hdr.appendChild(h1);"
      "var sm=document.createElement('small');sm.textContent='Progressive Browser Reader Mode — '+location.hostname;hdr.appendChild(sm);"
      "root.appendChild(hdr);"
      "var content=document.createElement('div');content.appendChild(clone);root.appendChild(content);"
      "body.appendChild(root);"
      "document.documentElement.appendChild(head);"
      "document.documentElement.appendChild(body);"
      "})();\n",
      bg, fg, muted, muted, link, codebg, link, muted);
  if (n < 0 || (size_t)n >= out_cap)
    return 0;
  return (size_t)n;
}

#ifdef __cplusplus
}
#endif

#endif // PB_PAGE_INJECT_H
