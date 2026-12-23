(() => {
"use strict";
const PROTOCOL_VERSION=1,pending=new Map();let nextId=1,hostReady=false,tracking=false,trackingFaulted=false,currentPeriod="today",lastStats=null;
const $=(s,r=document)=>r.querySelector(s),$$=(s,r=document)=>[...r.querySelectorAll(s)];
function setConnection(ready,version){hostReady=Boolean(ready);const state=$("#connectionState");$(".connection-dot",state).classList.toggle("is-connected",hostReady);$(".connection-dot",state).classList.toggle("is-offline",!hostReady);$("span:last-child",state).textContent=hostReady?"Система подключена":"Нет соединения";$("#hostNotice").hidden=hostReady&&!trackingFaulted;if(trackingFaulted){$("#hostNotice").querySelector("strong").textContent="Сбор активности остановлен";$("#hostNotice").querySelector("p").textContent="Обнаружена ошибка сохранения. Перезапустите приложение."; }$("#refreshButton").disabled=!hostReady;$("#trackingToggle").disabled=!hostReady||trackingFaulted;$("#timelineExport").disabled=!hostReady;$("#reportExport").disabled=!hostReady;$("#trackingToggle").textContent=trackingFaulted?"Сбор остановлен":hostReady?(tracking?"Приостановить сбор":"Возобновить сбор"):"Подключение...";if(version)$("#appVersion").textContent=version;$("#trackingLabel").textContent=trackingFaulted?"Сбор остановлен":hostReady?(tracking?"Сбор активности включён":"Сбор приостановлен"):"Сбор не подключён";$("#trackingDescription").textContent=trackingFaulted?"Обнаружена ошибка сохранения. Перезапустите приложение.":hostReady?(tracking?"Приложение записывает только метаданные активности.":"Новый сбор временно приостановлен."):"Ожидание системного модуля Windows.";$("#trackingDot").classList.toggle("is-live",hostReady&&tracking);$("#settingTracking").textContent=hostReady?(tracking?"Включён":"Приостановлен"):"Не подключён";}
function send(type,payload={}){if(!hostReady||!window.chrome?.webview)return Promise.reject(new Error("Системный модуль недоступен"));const id=String(nextId++);return new Promise((resolve,reject)=>{const timeout=window.setTimeout(()=>{pending.delete(id);reject(new Error("Системный модуль не ответил вовремя"));},10000);pending.set(id,{resolve,reject,timeout});try{window.chrome.webview.postMessage({version:PROTOCOL_VERSION,id,type,payload});}catch(error){window.clearTimeout(timeout);pending.delete(id);reject(error instanceof Error?error:new Error("Не удалось отправить запрос системному модулю."));}});}
function handleHostMessage(message){if(!message||typeof message!=="object")return;if(message.type==="host.error"){showError(new Error(message.payload?.message||"Ошибка обмена с системным модулем."));return;}if(message.type==="host.ready"){tracking=Boolean(message.payload?.tracking);trackingFaulted=Boolean(message.payload?.faulted);setConnection(true,message.payload?.version);send("stats.get",{period:currentPeriod}).then(renderStats).catch(showError);return;}if(message.type==="tracking.state"){tracking=Boolean(message.payload?.tracking);trackingFaulted=Boolean(message.payload?.faulted);setConnection(hostReady,message.payload?.version);return;}if(message.id&&pending.has(String(message.id))){const request=pending.get(String(message.id));window.clearTimeout(request.timeout);pending.delete(String(message.id));if(message.error)request.reject(new Error(String(message.error)));else request.resolve(message.payload??{});}if(message.type==="stats.updated")renderStats(message.payload);}
function showError(error){const notice=$("#hostNotice");notice.hidden=false;notice.querySelector("strong").textContent="Операция не выполнена";notice.querySelector("p").textContent=error?.message||"Произошла неизвестная ошибка.";}function showSuccess(message){const notice=$("#hostNotice");notice.hidden=false;notice.querySelector("strong").textContent="Готово";notice.querySelector("p").textContent=message;}
function formatDuration(ms){const total=Math.max(0,Math.floor(Number(ms||0)/60000));const h=Math.floor(total/60),m=total%60;return h?String(h)+" ч "+String(m)+" мин":String(m)+" мин";}
function createBarSvg(value,max,className,label){const ns="http://www.w3.org/2000/svg";const height=Math.max(value?3:1,(value/Math.max(1,max))*100);const svg=document.createElementNS(ns,"svg");svg.setAttribute("viewBox","0 0 18 100");svg.setAttribute("preserveAspectRatio","none");svg.setAttribute("class",className+"-svg");svg.setAttribute("role","img");svg.setAttribute("aria-label",label);const title=document.createElementNS(ns,"title");title.textContent=label;const rect=document.createElementNS(ns,"rect");rect.setAttribute("x","0");rect.setAttribute("y",String(100-height));rect.setAttribute("width","18");rect.setAttribute("height",String(height));rect.setAttribute("rx","2");rect.setAttribute("class",className);svg.append(title,rect);return svg;}
function renderHourly(items){const root=$("#hourlyChart");root.replaceChildren();if(!Array.isArray(items)||!items.length){root.textContent="Нет данных за выбранный период.";return;}const max=Math.max(1,...items.map(x=>Number(x.durationMs)||0));const chart=document.createElement("div");chart.className="hourly-bars";items.forEach(item=>{const cell=document.createElement("div");cell.className="hourly-cell";const value=Number(item.durationMs)||0;const labelText=String(item.label)+": "+formatDuration(value);cell.append(createBarSvg(value,max,"hourly-bar",labelText));const label=document.createElement("span");label.textContent=Number(item.hour)%3===0?item.label:"";cell.append(label);chart.append(cell);});root.append(chart);const caption=document.createElement("div");caption.className="chart-caption";caption.textContent="Активное время по локальному времени · сегодня";root.append(caption);}
function renderDaily(items){const root=$("#heatmap");root.replaceChildren();if(!Array.isArray(items)||!items.length){root.textContent="Нет данных за выбранный период.";return;}const max=Math.max(1,...items.map(x=>Number(x.durationMs)||0));const grid=document.createElement("div");grid.className="daily-bars";grid.dataset.count=String(items.length);items.forEach(item=>{const cell=document.createElement("div");cell.className="daily-cell";const value=Number(item.durationMs)||0;const labelText=String(item.date)+": "+formatDuration(value);cell.append(createBarSvg(value,max,"daily-bar",labelText));const label=document.createElement("span");label.textContent=item.date;cell.append(label);grid.append(cell);});root.append(grid);}function renderApps(items){const body=$("#appsTable");body.replaceChildren();if(!Array.isArray(items)||!items.length){const row=document.createElement("tr"),cell=document.createElement("td");cell.colSpan=4;cell.className="table-empty";cell.textContent="Нет записей об активных приложениях за выбранный период.";row.append(cell);body.append(row);return;}items.forEach(app=>{const row=document.createElement("tr");[app.name||"Неизвестно",app.category||"Другое",app.time||formatDuration(app.durationMs),String((Number(app.share)||0).toFixed(1))+"%"].forEach(value=>{const cell=document.createElement("td");cell.textContent=String(value);row.append(cell);});body.append(row);});}
function renderTimeline(items,count){const root=$("#timelineEvents");if(!root)return;root.replaceChildren();const shown=Array.isArray(items)?items.length:0;$("#timelineCount").textContent=shown===Number(count)?"Показано "+shown+" событий":"Показано "+shown+" из "+(Number(count)||0)+" событий";if(!Array.isArray(items)||!items.length){const empty=document.createElement("div");empty.className="large-empty";const icon=document.createElement("div");icon.className="empty-icon";icon.textContent="◷";const strong=document.createElement("strong");strong.textContent="История ещё не сформирована";const span=document.createElement("span");span.textContent="За выбранный период нет сохранённых временных сегментов.";empty.append(icon,strong,span);root.append(empty);return;}const list=document.createElement("div");list.className="timeline-list";const names={active:"Активность",idle:"Бездействие",locked:"Заблокировано",sleep:"Сон"};items.slice().reverse().forEach(item=>{const row=document.createElement("div");row.className="timeline-row";const time=document.createElement("div");time.className="timeline-time";const start=new Date(Number(item.start)),end=new Date(Number(item.end));time.textContent=start.toLocaleTimeString("ru-RU",{hour:"2-digit",minute:"2-digit"})+" — "+end.toLocaleTimeString("ru-RU",{hour:"2-digit",minute:"2-digit"});const main=document.createElement("div");main.className="timeline-main";const title=document.createElement("strong");title.textContent=item.process||names[item.state]||"Системное событие";const sub=document.createElement("span");sub.textContent=(names[item.state]||item.state)+" · "+(item.date||"");main.append(title,sub);const duration=document.createElement("span");duration.className="timeline-duration";duration.textContent=formatDuration(item.durationMs);row.append(time,main,duration);list.append(row);});root.append(list);}
function renderHeatmap(data){const root=$("#activityHeatmap");if(!root)return;root.replaceChildren();if(!Array.isArray(data)||data.length!==7){root.textContent="Нет данных для карты активности.";return;}const labels=["Вс","Пн","Вт","Ср","Чт","Пт","Сб"];const values=data.flatMap(day=>Array.isArray(day)?day.map(x=>Math.max(0,Number(x)||0)):[]);const max=Math.max(1,...values);data.forEach((day,index)=>{if(!Array.isArray(day)||day.length!==24)return;const row=document.createElement("div");row.className="heatmap-row";const label=document.createElement("span");label.className="heatmap-day";label.textContent=labels[index];row.append(label);const cells=document.createElement("div");cells.className="heatmap-cells";day.forEach((raw,hour)=>{const value=Math.max(0,Number(raw)||0);const cell=document.createElement("span");const level=value===0?0:Math.min(4,Math.max(1,Math.ceil(value/max*4)));cell.className="heatmap-cell heat-level-"+level;cell.title=labels[index]+", "+String(hour).padStart(2,"0")+":00 — "+formatDuration(value);cell.setAttribute("role","img");cell.setAttribute("aria-label",cell.title);cells.append(cell);});row.append(cells);root.append(row);});const axis=document.createElement("div");axis.className="heatmap-axis";const spacer=document.createElement("span");const tickLabels=document.createElement("div");["00","06","12","18","24"].forEach(value=>{const mark=document.createElement("span");mark.textContent=value;tickLabels.append(mark);});axis.append(spacer,tickLabels);root.append(axis);}
function renderCategoryBreakdown(items){const root=$("#categoryBreakdown");if(!root)return;root.replaceChildren();if(!Array.isArray(items)||!items.length){root.textContent="Нет классифицированной активности за выбранный период.";return;}const total=items.reduce((sum,item)=>sum+Math.max(0,Number(item.durationMs)||0),0);items.slice().sort((a,b)=>(Number(b.durationMs)||0)-(Number(a.durationMs)||0)).forEach(item=>{const row=document.createElement("div");row.className="category-row";const head=document.createElement("div");head.className="category-row-head";const name=document.createElement("strong");name.textContent=String(item.category||"Другое");const value=document.createElement("span");value.textContent=String(item.time||formatDuration(item.durationMs));head.append(name,value);const track=document.createElement("div");track.className="category-track";const svg=document.createElementNS("http://www.w3.org/2000/svg","svg");svg.setAttribute("viewBox","0 0 100 6");svg.setAttribute("preserveAspectRatio","none");svg.setAttribute("class","category-fill-svg");svg.setAttribute("role","img");const fill=document.createElementNS("http://www.w3.org/2000/svg","rect");fill.setAttribute("x","0");fill.setAttribute("y","0");fill.setAttribute("width",String(total?Math.min(100,Math.max(0,Number(item.durationMs)||0)/total*100):0));fill.setAttribute("height","6");fill.setAttribute("rx","3");fill.setAttribute("class","category-fill");svg.append(fill);track.append(svg);row.append(head,track);root.append(row);});}
function renderComparison(value){const root=$("#periodComparison");if(!root)return;root.replaceChildren();const entries=[["Активное время",value?.activePercent,value?.previousActive],["Работа, учёба и код",value?.productivePercent,value?.previousProductive]];entries.forEach(([label,change,previous])=>{const row=document.createElement("div");row.className="comparison-row";const title=document.createElement("strong");title.textContent=label;const detail=document.createElement("span");if(change===null||change===undefined){detail.textContent="Недостаточно данных для сравнения · прошлый период: "+(previous||"—");detail.className="comparison-neutral";}else{const number=Number(change);detail.textContent=(number>0?"+":"")+number.toFixed(1)+"% · прошлый период: "+(previous||"—");detail.className=number>0?"comparison-up":number<0?"comparison-down":"comparison-neutral";}row.append(title,detail);root.append(row);});}
function renderStats(data) {
    if (!data || typeof data !== "object") return;
    lastStats = data;
    const values = {
        active: data.active ?? "—",
        idle: data.idle ?? "—",
        apps: data.appCount ?? "—",
        session: data.averageSession ?? "—",
        work: data.work ?? "—",
        locked: data.locked ?? "—",
        sleep: data.sleep ?? "—"
    };
    Object.entries(values).forEach(([key, value]) => {
        const node = $('[data-metric="' + key + '"]');
        if (node) node.textContent = String(value);
    });
    const details = data.details || {};
    Object.entries(details).forEach(([key, value]) => {
        const node = $('[data-metric-detail="' + key + '"]');
        if (node) node.textContent = String(value);
    });
    if (Array.isArray(data.topApps) && data.topApps.length) {
        $("#topApps").replaceChildren();
        data.topApps.slice(0, 6).forEach(app => {
            const row = document.createElement("div");
            row.className = "app-row";
            const name = document.createElement("strong");
            name.textContent = String(app.name ?? "Неизвестное приложение");
            const time = document.createElement("span");
            time.textContent = String(app.time ?? "—");
            row.append(name, time);
            $("#topApps").append(row);
        });
    } else {
        $("#topApps").textContent = "Нет записей за выбранный период.";
    }
    renderHourly(data.hourly);
    renderDaily(data.daily);
    renderApps(data.apps);
    renderTimeline(data.timeline, data.timelineCount);
    renderCategoryBreakdown(data.categoryBreakdown);
    renderComparison(data.comparison);
    renderHeatmap(data.heatmap);
    const summary = $("#reportSummary");
    if (summary) {
        summary.replaceChildren();
        const heading = document.createElement("strong");
        heading.textContent = "Итоги выбранного периода";
        const detail = document.createElement("span");
        detail.textContent = "Активность: " + (data.active ?? "—") +
            " · Бездействие: " + (data.idle ?? "—") +
            " · Работа, учёба и код: " + (data.work ?? "—") +
            " · Приложений: " + (data.appCount ?? 0) +
            " · Пиковый час: " + (data.peakHour === null || data.peakHour === undefined
                ? "нет данных" : String(data.peakHour).padStart(2, "0") + ":00") +
            ". Сравнение показано выше.";
        summary.append(heading, detail);
    }
}
async function loadSettings() {
    if (!hostReady) return;
    try {
        const data = await send("settings.get");
        const select = $("#retentionDays");
        if (select) {
            select.value = String(data.retentionDays);
            select.disabled = false;
        }
        const autoStart = $("#autoStart");
        if (autoStart) { autoStart.checked = Boolean(data.autoStart); autoStart.disabled = false; }
        const count = $("#storedSegments");
        if (count) count.textContent = String(data.storedSegments ?? 0);
        const clear = $("#clearHistory");
        if (clear) clear.disabled = false;
        const createBackup = $("#createBackup");
        if (createBackup) createBackup.disabled = false;
        const restoreBackup = $("#restoreBackup");
        if (restoreBackup) restoreBackup.disabled = false;
        const excluded = $("#excludedProcesses");
        if (excluded) { excluded.value = Array.isArray(data.excludedProcesses) ? data.excludedProcesses.join("\n") : ""; excluded.disabled = false; }
        const manual = $("#manualCategories");
        if (manual) {
            manual.value = data.manualCategories && typeof data.manualCategories === "object"
                ? Object.entries(data.manualCategories).map(([name, category]) => name + " = " + category).join("\n") : "";
            manual.disabled = false;
        }
        const saveRules = $("#saveAppRules");
        if (saveRules) saveRules.disabled = false;
    } catch (error) {
        showError(error);
    }
}
function navigate(page){const target=$("#page-"+page);if(!target)return;$(".page").forEach(node=>node.classList.toggle("is-visible",node===target));$(".nav-link").forEach(node=>{const active=node.dataset.page===page;node.classList.toggle("is-active",active);if(active)node.setAttribute("aria-current","page");else node.removeAttribute("aria-current");});$("#breadcrumbCurrent").textContent=target.dataset.title||"Раздел";if(lastStats){renderApps(lastStats.apps);renderTimeline(lastStats.timeline,lastStats.timelineCount);}}
$(".nav-link").forEach(button=>button.addEventListener("click",()=>{navigate(button.dataset.page);if(button.dataset.page==="settings")loadSettings();}));$$("[data-go]").forEach(button=>button.addEventListener("click",()=>navigate(button.dataset.go)));$("#settingsShortcut").addEventListener("click",()=>{navigate("settings");loadSettings();});
$$(".period-button").forEach(button=>button.addEventListener("click",async()=>{currentPeriod=button.dataset.period;$$(".period-button").forEach(node=>node.classList.toggle("is-selected",node===button));if(hostReady){try{renderStats(await send("stats.get",{period:currentPeriod}));}catch(error){showError(error);}}}));
$("#refreshButton").addEventListener("click",async()=>{try{renderStats(await send("stats.get",{period:currentPeriod}));}catch(error){showError(error);}});
$("#autoStart")?.addEventListener("change",async event=>{const control=event.currentTarget;control.disabled=true;try{const data=await send("settings.update",{autoStart:control.checked});control.checked=Boolean(data.autoStart);showSuccess(control.checked?"Автозапуск Windows включён.":"Автозапуск Windows отключён.");}catch(error){showError(error);await loadSettings();}finally{control.disabled=false;}});
$("#retentionDays")?.addEventListener("change",async event=>{const select=event.currentTarget;select.disabled=true;try{const data=await send("settings.update",{retentionDays:Number(select.value)});$("#storedSegments").textContent=String(data.storedSegments??0);showSuccess("Срок хранения сохранён.");}catch(error){showError(error);await loadSettings();}finally{select.disabled=false;}});
$("#saveAppRules")?.addEventListener("click",async()=>{
    const button=$("#saveAppRules");button.disabled=true;
    try{
        const excluded=[...new Set($("#excludedProcesses").value.split(/\r?\n/).map(x=>x.trim()).filter(Boolean))];
        const manual={};
        for(const raw of $("#manualCategories").value.split(/\r?\n/)){
            const line=raw.trim();if(!line)continue;
            const separator=line.indexOf("=");if(separator<1)throw new Error("Используйте формат: процесс = категория");
            const process=line.slice(0,separator).trim();const category=line.slice(separator+1).trim();
            if(!process||!category)throw new Error("В правиле должны быть указаны процесс и категория");
            manual[process]=category;
        }
        const data=await send("settings.update",{excludedProcesses:excluded,manualCategories:manual});
        $("#excludedProcesses").value=(data.excludedProcesses||[]).join("\n");
        $("#manualCategories").value=Object.entries(data.manualCategories||{}).map(([name,category])=>name+" = "+category).join("\n");
        showSuccess("Правила приложений сохранены.");
        if(lastStats)renderStats(await send("stats.get",{period:currentPeriod}));
    }catch(error){showError(error);}finally{button.disabled=false;}
});
$("#createBackup")?.addEventListener("click",async()=>{
    const button=$("#createBackup"),status=$("#backupStatus"),integrity=$("#backupIntegrity");
    button.disabled=true;status.textContent="Создание и проверка копии…";integrity.textContent="Проверка";
    try{
        const result=await send("backup.create");
        if(result.cancelled){status.textContent="Создание копии отменено.";integrity.textContent="—";return;}
        status.textContent="Резервная копия создана и проверена: "+String(result.fileName||"файл")+". Записей: "+String(result.storedSegments??0)+".";
        integrity.textContent="Проверена";
        showSuccess("Резервная копия успешно создана.");
    }catch(error){status.textContent="Не удалось создать резервную копию.";integrity.textContent="Ошибка";showError(error);}
    finally{button.disabled=false;}
});
$("#restoreBackup")?.addEventListener("click",async()=>{
    if(!window.confirm("Восстановить данные из резервной копии? Текущая история и настройки будут заменены содержимым выбранного файла."))return;
    const button=$("#restoreBackup"),status=$("#backupStatus"),integrity=$("#backupIntegrity");
    button.disabled=true;status.textContent="Проверка копии и восстановление…";integrity.textContent="Проверка";
    try{
        const result=await send("backup.restore");
        if(result.cancelled){status.textContent="Восстановление отменено.";integrity.textContent="—";return;}
        status.textContent="Данные восстановлены. Записей: "+String(result.storedSegments??0)+".";
        integrity.textContent=result.integrity==="ok"?"Целостность OK":"Не подтверждена";
        if(result.integrity!=="ok")throw new Error("После восстановления проверка целостности не подтвердила базу данных.");
        showSuccess("Резервная копия восстановлена.");
        await loadSettings();
        renderStats(await send("stats.get",{period:currentPeriod}));
    }catch(error){status.textContent="Восстановление не выполнено.";integrity.textContent="Ошибка";showError(error);}
    finally{button.disabled=false;}
});
$("#clearHistory")?.addEventListener("click",async()=>{if(!window.confirm("Удалить всю историю активности? Это действие нельзя отменить."))return;const button=$("#clearHistory");button.disabled=true;try{const data=await send("history.clear");$("#storedSegments").textContent=String(data.storedSegments??0);showSuccess("История очищена. Удалено записей: "+String(data.deletedSegments??0)+".");if(lastStats)renderStats(await send("stats.get",{period:currentPeriod}));}catch(error){showError(error);}finally{button.disabled=false;}});
$("#trackingToggle").addEventListener("click",async()=>{if(!hostReady)return;try{const result=await send(tracking?"tracking.pause":"tracking.resume");tracking=Boolean(result.tracking);setConnection(true,result.version);}catch(error){showError(error);}});
$("#timelineExport").addEventListener("click",()=>send("export.timeline",{period:currentPeriod}).then(result=>showSuccess(result.cancelled?"Экспорт отменён.":"Хронология экспортирована в CSV-файл.")).catch(showError));$("#reportExport").addEventListener("click",()=>send("export.report",{period:currentPeriod}).then(result=>showSuccess(result.cancelled?"Экспорт отменён.":"Отчёт экспортирован в CSV-файл.")).catch(showError));$("#manageRules").addEventListener("click",()=>send("categories.open").catch(showError));$("#addGoal").addEventListener("click",()=>send("goals.create").catch(showError));
if(window.chrome?.webview){window.chrome.webview.addEventListener("message",event=>handleHostMessage(event.data));window.chrome.webview.postMessage({version:PROTOCOL_VERSION,type:"ui.ready"});}else{setConnection(false);$("#connectionState span:last-child").textContent="Режим предпросмотра";$("#hostNotice p").textContent="Откройте приложение через Windows-оболочку, чтобы подключить сбор данных. В браузере реальные системные данные недоступны.";}
})();