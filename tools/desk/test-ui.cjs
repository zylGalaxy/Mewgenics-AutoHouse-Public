const {chromium}=require('playwright-core');
const fs=require('node:fs'), path=require('node:path');
(async()=>{
 const [address,folder,chrome,mode]=process.argv.slice(2);
 const browser=await chromium.launch({executablePath:chrome,headless:true});
 try{
 const p=await browser.newPage({viewport:{width:1440,height:900},locale:'zh-CN'}),errors=[];
 p.setDefaultTimeout(20000);p.on('pageerror',e=>{console.log(e.message);errors.push(e.message)});
 p.on('response',async r=>{if(!r.ok()){errors.push('HTTP '+r.status()+' '+JSON.parse(r.request().postData()).op);console.log('HTTP',r.status(),(await r.text()).slice(0,350))}});
 fs.mkdirSync(folder,{recursive:true});
 const snap=async name=>{await p.waitForTimeout(240);await p.screenshot({path:path.join(folder,name+'.png')});const w=await p.evaluate(()=>[document.documentElement.clientWidth,document.documentElement.scrollWidth]);if(w[1]>w[0]+2)throw Error(name+' overflows '+w)};
 const act=(k,v)=>p.locator('[data-do="'+k+'"]'+(v?'[data-val="'+v+'"]':'')).first().click();
 const go=async name=>{await act('go',name);await p.waitForSelector('#main h1')};
 await p.goto(fs.readFileSync(address,'utf8').trim());
 await p.waitForSelector('.house',{timeout:14000}).catch(async()=>{throw Error(await p.locator('body').innerText())});
 await snap('01-home');console.log(await p.locator('#stamp').innerText());
 if(mode==='scarcity')await p.waitForSelector('[data-emergency]');
 if(mode==='rivals'){
  await act('room','Floor2_Small');
  await p.getByText('互相仇视',{exact:false}).first().waitFor();
  await snap('rival-pair');await act('close');
 }
 await go('roster');
 if(mode==='early'){
  await p.selectOption('#filter','hurt');
  await p.locator('.catrow').first().click();
  const details=await p.locator('dialog').innerText();
  if(!details.includes('毁容')||!details.includes('已退休'))throw Error('Early injury or retirement not shown');
  await snap('early-injury');await act('close');
 }
 await p.selectOption('#filter','born');console.log('births',await p.locator('#hits').innerText());await snap('02-roster');
 await p.selectOption('#filter','resident');
 for(let i=0;i<2;i++){await p.locator('.catrow').nth(i).click();await p.locator('dialog [data-do="choose"]').click()}
 await act('compare');await snap('03-compare');await act('close');
 await go('targets');await p.waitForSelector('.entry,.paper details');await act('source','global');
 await p.fill('#kw','Sparks');await p.waitForTimeout(700);await p.waitForSelector('#matches details');await snap('04-targets');
 await p.waitForSelector('[data-do="trait"][data-val="active/Sparks"]'); {
 await act('trait','active/Sparks');await act('checkGoal');await p.waitForSelector('#goals h3');await snap('05-donors')}
 await go('care');await p.waitForSelector('.strip,.big');await snap('06-care');
 await go('rooms');await p.waitForSelector('#piece');await snap('07-rooms');
 await go('team');await p.waitForSelector('#teamContent.split');await snap('08-team');
 if(await p.locator('[data-do="pick"]').count()){await act('pick');await p.waitForSelector('#teamContent.split');await act('resetTeam');await p.waitForSelector('#teamContent.split')}
 await act("teamMode");await p.waitForSelector("#teamContent.split");
 if(!(await p.locator("#teamContent").innerText()).includes("守家资格已核实"))throw Error("Missing defense evidence");
 await snap("defense");
 await act("teamMode");await p.waitForSelector("#teamContent.split");
 if(mode==="progress"){
  await p.route("**/report",async route=>{
   if(route.request().postDataJSON().op!=="batch")return route.continue();
   await new Promise(resolve=>setTimeout(resolve,650));
   await route.fulfill({json:{success:true}});
  });
  const job=p.evaluate(()=>runBatch({mode:"confirm",actions:[{},{}]}));
  await p.waitForSelector("#batchSeconds");
  await p.keyboard.press("Escape");
  if(!await p.locator("#popup").isVisible())throw Error("Progress lost");
  if(!await p.evaluate(()=>runBatch({mode:"review"}).then(()=>false,()=>true)))throw Error("Duplicate admitted");
  await snap("batch-progress");await job;
  if(await p.locator("#popup").isVisible())throw Error("Stuck progress dialog");
 }
 await go('evolution');await p.waitForSelector('table');await snap('evolution');
 await go('forecast');await p.waitForSelector('#days');await snap('09-forecast');
 await go('history');await snap('10-history');
 if(mode==='absence'){
  await p.getByText(/暂未见到的住户 · 1/).waitFor();
  if(!(await p.locator('#main').innerText()).includes('Strahd'))throw Error('Missing resident omitted');
 }
 await act('diagnostic');
 const summary=JSON.parse(await p.locator('dialog pre').innerText());
 if(!(summary.count.cats>0)||Object.keys(summary).sort().join(',')!=='build,count,edition,online,record_ready,schema,tasks_ready')throw Error('Invalid diagnostic');
 const [download]=await Promise.all([p.waitForEvent('download'),act('downloadDiagnostic')]);
 if(JSON.stringify(JSON.parse(fs.readFileSync(await download.path(),'utf8')))!==JSON.stringify(summary))throw Error('Diagnostic content changed');
 await snap('diagnostic');await act('close');
 await go('settings');await snap('11-settings');
 if(mode==='settings'||mode==='early'){
  await go('targets');await p.waitForSelector('#matches details');
  await act('source','catalog');await p.fill('#kw','Sparks');await p.waitForSelector('[data-do="trait"][data-val="active/Sparks"]');
  if(!await p.locator('#selection [data-val="active/Sparks"]').count())throw Error("selection lost");
  await p.fill('#scheme','回归技能组');await act('saveGroup');await p.getByText('已保存到当前存档的手册').first().waitFor();
  await p.waitForSelector('#matches details');await act('clear');await act('source','groups');await p.waitForSelector('#matches details');
  await act('add');await p.fill('#scheme','回归方案');await Promise.all([p.waitForResponse(r=>r.url().endsWith('/report')&&r.request().postData()?.includes('profile')),act('saveProfile')]);await p.waitForTimeout(500);await p.waitForSelector('#matches details');await act('source','saved');
  await p.getByText('回归方案',{exact:true}).first().waitFor();await snap('saved');
  await go('settings');
  await p.check('#donate');await p.check('#npc2');await act('saveSettings');
  if(mode==='early'){
   await p.waitForSelector('#noRecipients');
   if(!(await p.locator('#noRecipients').innerText()).includes('均不接收')||await p.locator('.recipient').count())
    throw Error('Unavailable recipient offered');
   console.log('Closed NPC confirmed, no recipient offered');
  }else await p.waitForSelector('.recipient');
  await snap('donate');
  await go('settings');await p.uncheck('#donate');await act('saveSettings');await p.waitForSelector('.big');
 }
 if(mode==='scarcity'){
  await go('rooms');await p.waitForSelector('#piece');
  if(!await p.locator('[data-do="furniture"]').isDisabled()||!await p.locator('#inventoryNotice').isVisible())throw Error('Empty inventory action enabled');
  await p.selectOption('#scope','small');
  if(await p.locator('[data-do="furniture"]').isDisabled())throw Error('Alternative scope blocked');
  await act('plan');await p.waitForSelector('dialog[open]');
  await p.locator('dialog .loading').waitFor({state:'hidden',timeout:60000});
  await snap('fresh-plan');await act('close');
  await go('forecast');await p.waitForSelector('#days');
  if(!await p.locator('[data-do="runForecast"]').isDisabled())throw Error('Forecast offered without profiles');
  await p.getByText('先保存育种目标',{exact:true}).waitFor();await snap('fresh-forecast');
 }
 if(mode==='compute'){
  for(const [name,op] of [['rooms','plan'],['rooms','furniture'],['forecast','runForecast']]){
   await go(name);await act(op);await p.waitForSelector('dialog[open]');await p.locator('dialog .loading').waitFor({state:'hidden',timeout:260000});console.log(op,(await p.locator('dialog').innerText()).slice(0,280));await snap(op);await act('close')
  }
 }
 await go('home');await p.setViewportSize({width:1280,height:720});await snap('12-720p');
 await p.setViewportSize({width:760,height:840});await snap('13-narrow');
 if(errors.length)throw Error(errors.join(','));
 console.log('all views passed');
 }finally{await browser.close()}
})().catch(e=>{console.error(e);process.exitCode=1})
