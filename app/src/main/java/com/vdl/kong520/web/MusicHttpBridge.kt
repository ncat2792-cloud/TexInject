package com.vdl.kong520.web

import android.webkit.CookieManager
import android.webkit.JavascriptInterface
import android.webkit.WebView
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import org.json.JSONException
import org.json.JSONObject

/** Narrow POST transport for the music document; the original MusicBridge signatures stay unchanged. */
internal class MusicHttpBridge(private val ticket: String, private val documentUrl: String) {
    @JavascriptInterface
    fun post(url: String, headersJson: String?, bodyBase64: String): String {
        if (!TrustedWebOrigin.musicPermits(documentUrl, url)) return failure("音乐 POST 目标必须与页面同源")
        return try {
            val headers = JSONObject(headersJson ?: "{}")
            CookieManager.getInstance().getCookie(url)?.let { headers.put("Cookie", it) }
            val arguments = JSONObject()
                .put("url", url)
                .put("headers", headers)
                .put("ticket", ticket)
                .put("method", "POST")
                .put("bodyBase64", bodyBase64)
            val reply = nativeData(Native.action("web", "musicRequest", arguments.toString()))
            val manager = CookieManager.getInstance()
            val cookies = reply.getJSONArray("cookies")
            repeat(cookies.length()) { manager.setCookie(url, cookies.getString(it)) }
            reply.toString()
        } catch (error: NativeFailure) {
            failure(error.message ?: "音乐 POST 请求失败")
        } catch (error: SecurityException) {
            failure(error.message ?: "音乐 POST 权限不足")
        } catch (error: JSONException) {
            failure(error.message ?: "音乐 POST 响应格式错误")
        }
    }

    private fun failure(message: String) = JSONObject().put("error", message).toString()

    companion object {
        const val INTERFACE_NAME = "InfiniteTextureHttp"

        fun inject(view: WebView) {
            view.evaluateJavascript(SCRIPT, null)
        }

        internal fun script(): String = SCRIPT

        private const val SCRIPT = """(function(){
const native=window.InfiniteTextureHttp;
if(!native||window.__infiniteTexturePostBridge)return;
window.__infiniteTexturePostBridge=true;
function bytesBase64(bytes){let text='';for(let i=0;i<bytes.length;i++)text+=String.fromCharCode(bytes[i]);return btoa(text)}
function hasHeader(headers,name){return headers instanceof Headers?headers.has(name):Object.keys(headers).some(key=>key.toLowerCase()===name.toLowerCase())}
function setHeader(headers,name,value){if(headers instanceof Headers){headers.set(name,value);return}for(const key of Object.keys(headers))if(key.toLowerCase()===name.toLowerCase())delete headers[key];headers[name]=value}
async function encodeFormData(body,headers){
 const boundary='----InfiniteTexture'+Date.now().toString(16)+Math.floor(Math.random()*0x100000000).toString(16);
 const encoder=new TextEncoder();const segments=[];
 for(const pair of body.entries()){
  const name=pair[0],value=pair[1];
  let head='--'+boundary+'\r\nContent-Disposition: form-data; name="'+String(name).replace(/"/g,'%22')+'"';
  let data;
  if(value instanceof Blob){const filename=(value.name||'blob').replace(/"/g,'%22');head+='; filename="'+filename+'"\r\nContent-Type: '+(value.type||'application/octet-stream')+'\r\n\r\n';data=new Uint8Array(await value.arrayBuffer())}
  else{head+='\r\n\r\n';data=encoder.encode(String(value))}
  segments.push(encoder.encode(head),data,encoder.encode('\r\n'));
 }
 segments.push(encoder.encode('--'+boundary+'--\r\n'));
 const size=segments.reduce((total,item)=>total+item.length,0);const combined=new Uint8Array(size);let offset=0;
 for(const item of segments){combined.set(item,offset);offset+=item.length}
 if(!hasHeader(headers,'Content-Type'))setHeader(headers,'Content-Type','multipart/form-data; boundary='+boundary);
 return bytesBase64(combined);
}
async function encodeBody(body,headers){
 if(body==null)return '';
 if(typeof body==='string')return bytesBase64(new TextEncoder().encode(body));
 if(body instanceof URLSearchParams){if(!hasHeader(headers,'Content-Type'))setHeader(headers,'Content-Type','application/x-www-form-urlencoded;charset=UTF-8');return bytesBase64(new TextEncoder().encode(body.toString()))}
 if(body instanceof FormData)return encodeFormData(body,headers);
 if(body instanceof Blob){if(body.type&&!hasHeader(headers,'Content-Type'))setHeader(headers,'Content-Type',body.type);return bytesBase64(new Uint8Array(await body.arrayBuffer()))}
 if(body instanceof ArrayBuffer)return bytesBase64(new Uint8Array(body));
 if(ArrayBuffer.isView(body))return bytesBase64(new Uint8Array(body.buffer,body.byteOffset,body.byteLength));
 throw new TypeError('Unsupported music POST body');
}
function decodeBody(value){const binary=atob(value||'');const bytes=new Uint8Array(binary.length);for(let i=0;i<binary.length;i++)bytes[i]=binary.charCodeAt(i);return bytes}
function fireEvent(target,name,loaded=0,total=0){const EventType=typeof ProgressEvent==='function'?ProgressEvent:Event;const event=new EventType(name,{lengthComputable:total>0,loaded:loaded,total:total});if(typeof target.dispatchEvent==='function')target.dispatchEvent(event);else{const handler=target['on'+name];if(handler)handler(event)}}
function headerObject(headers){const result={};if(headers instanceof Headers)headers.forEach((value,key)=>result[key]=value);else Object.assign(result,headers);return result}
function invoke(url,headers,body){const result=JSON.parse(native.post(url,JSON.stringify(headerObject(headers)),body));if(result.error)throw new TypeError(result.error);return result}
const originalFetch=window.fetch.bind(window);
window.fetch=function(input,init){
 const method=String((init&&init.method)||(input&&input.method)||'GET').toUpperCase();
 if(method!=='POST')return originalFetch(input,init);
 const url=typeof input==='string'?input:(input&&input.url?input.url:String(input));
 const headers=new Headers((init&&init.headers)||(input&&input.headers)||{});
 const bodySource=init&&Object.prototype.hasOwnProperty.call(init,'body')?init.body:(input instanceof Request?input.clone().text():null);
 return Promise.resolve(bodySource).then(body=>encodeBody(body,headers)).then(encoded=>invoke(url,headers,encoded))
  .then(reply=>new Response(decodeBody(reply.body),{status:reply.status,statusText:'HTTP '+reply.status,headers:reply.headers||{}}));
};
const prototype=XMLHttpRequest.prototype;
const originalOpen=prototype.open;
const originalSet=prototype.setRequestHeader;
const originalSend=prototype.send;
const originalAbort=prototype.abort;
prototype.open=function(method,url){this.__itMethod=String(method).toUpperCase();this.__itUrl=String(url);this.__itHeaders={};this.__itAborted=false;this.__itStarted=false;this.__itCompleted=false;return originalOpen.apply(this,arguments)};
prototype.abort=function(){if(this.__itMethod!=='POST')return originalAbort.apply(this,arguments);if(this.__itCompleted)return;this.__itAborted=true;if(!this.__itStarted)return;const define=(key,value)=>Object.defineProperty(this,key,{value:value,configurable:true});define('readyState',0);define('status',0);define('statusText','');fireEvent(this,'abort');fireEvent(this,'loadend')};
prototype.setRequestHeader=function(name,value){if(this.__itMethod==='POST')this.__itHeaders[name]=value;return originalSet.apply(this,arguments)};
prototype.send=function(body){
 if(this.__itMethod!=='POST')return originalSend.apply(this,arguments);
 const xhr=this;
 xhr.__itStarted=true;
 fireEvent(xhr,'loadstart');
 if(xhr.upload)fireEvent(xhr.upload,'loadstart');
 Promise.resolve(encodeBody(body,xhr.__itHeaders)).then(encoded=>{
  if(xhr.__itAborted)return;
  if(xhr.upload){fireEvent(xhr.upload,'progress',encoded.length,encoded.length);fireEvent(xhr.upload,'load',encoded.length,encoded.length);fireEvent(xhr.upload,'loadend',encoded.length,encoded.length)}
  const reply=invoke(xhr.__itUrl,xhr.__itHeaders,encoded);
  if(xhr.__itAborted)return;
  const bytes=decodeBody(reply.body);
  const text=new TextDecoder().decode(bytes);
  xhr.__itResponseHeaders=reply.headers||{};
  const responseHeader=name=>{const wanted=String(name).toLowerCase();for(const key of Object.keys(xhr.__itResponseHeaders))if(key.toLowerCase()===wanted)return xhr.__itResponseHeaders[key];return null};
  xhr.getResponseHeader=responseHeader;
  xhr.getAllResponseHeaders=()=>Object.keys(xhr.__itResponseHeaders).map(key=>key+': '+xhr.__itResponseHeaders[key]).join('\r\n');
  const define=(key,value)=>Object.defineProperty(xhr,key,{value:value,configurable:true});
  let response;
  const responseType=xhr.responseType||'';
  if(responseType==='arraybuffer')response=bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength);
  else if(responseType==='blob')response=new Blob([bytes],{type:responseHeader('content-type')||''});
  else if(responseType==='json')response=text?JSON.parse(text):null;
  else if(responseType===''||responseType==='text')response=text;
  else throw new TypeError('Unsupported music XHR responseType');
  define('status',reply.status);define('statusText','HTTP '+reply.status);define('responseText',text);define('response',response);define('responseURL',xhr.__itUrl);define('readyState',4);
  xhr.__itCompleted=true;
  fireEvent(xhr,'readystatechange');fireEvent(xhr,'progress',bytes.length,bytes.length);fireEvent(xhr,'load',bytes.length,bytes.length);fireEvent(xhr,'loadend',bytes.length,bytes.length);
 }).catch(error=>{if(xhr.__itAborted)return;fireEvent(xhr,'error');fireEvent(xhr,'loadend')})
};
})();"""
    }
}
